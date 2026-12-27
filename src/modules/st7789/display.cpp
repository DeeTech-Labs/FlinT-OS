#include "display/display.h"
#include "board/device_config.h"
#if FLINT_HAS_BACKLIGHT
#include "hardware/peripherals.h"
#endif
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "st7789.h"
#include <array>
#include <cstring>
#include <memory>
#include <new>
#include <type_traits>

namespace {
constexpr uint16_t Background = 0x1082, RecoveryColor = 0xf7bf, Accent = 0x8f3d;
constexpr int Width = FLINT_DESIGN_W, Height = FLINT_DESIGN_H;
flint::modules::St7789 panel;
struct PixelDeleter {
    void operator()(uint16_t *buffer) const {
        heap_caps_free(buffer);
    }
};
std::unique_ptr<uint16_t, PixelDeleter> pixels;
// Optional PSRAM scratch. Holds the previous pixels inside the dirty area
// during comparison; the rest need not match GRAM between frames.
std::unique_ptr<uint16_t, PixelDeleter> prior;
// The old scene is consumed before any transfer starts. Reuse its storage for
// the DMA stripe, then reconstruct the scene only after the complete frame succeeds.
// This stays internal and available to recovery even without a framebuffer.
union DisplayScratch {
    FlintRender::Scene previous;
    std::array<uint16_t, flint::modules::St7789::MaxTransferPixels> row;
};
static_assert(Width <= FLINT_FB_MAX_W);
static_assert(std::is_trivially_copyable_v<FlintRender::Scene>);
static_assert(sizeof(DisplayScratch) == sizeof(DisplayScratch::row));
static_assert(sizeof(DisplayScratch::row) <= 4092);
// The stripe holds at least two full rows. Keep non-final RGB565 writes word-sized
// even for odd window widths; the last write never pads past the window.
constexpr int stripeRows(int width) {
    const int rows = flint::modules::St7789::MaxTransferPixels / width;
    return rows - (rows * width) % 2;
}
constexpr int FullRows = stripeRows(Width);
static_assert(FullRows > 0);
DMA_ATTR DisplayScratch scratch{.row = {}};
bool havePrevious = false;
bool displayEnabled = false;
uint64_t frames{}, shiftedFrames{}, recoveries{}, errors{}, maxRasterUs{}, maxCopyUs{}, maxSpiUs{};
uint64_t totalCopyUs{}, totalSpiUs{}, transferredPixels{}, pixelTransfers{};

using FlintRender::Bounds;
struct Windows {
    std::array<Bounds, 8> regions{};
    size_t count{};
};

int area(Bounds b) {
    return b.w * b.h;
}

bool solidBackground(const FlintRender::Scene &scene) {
    const auto &op = scene.ops[0];
    return scene.valid && scene.count && op.kind == FlintRender::Rect && op.x == 0 && op.y == 0 &&
        op.w == Width && op.h == Height;
}

// Edge transitions keep the background fixed and move every other operation
// by exactly the same amount. Compare fields explicitly, never struct padding.
int horizontalShift(const FlintRender::Scene &before, const FlintRender::Scene &after) {
    using namespace FlintRender;
    if (!before.valid || before.width != after.width || before.height != after.height ||
        before.resourceRevision != after.resourceRevision || before.count != after.count ||
        after.count < 2 || after.count > MaxOps || before.used != after.used ||
        after.used > MaxData || std::memcmp(before.data, after.data, after.used))
        return 0;
    const int dx = after.ops[1].x - before.ops[1].x;
    if (!dx || dx < -Width / 2 || dx > Width / 2)
        return 0;
    for (int i = 0; i < after.count; ++i) {
        const auto &a = before.ops[i], &b = after.ops[i];
        if (a.kind != b.kind || a.font != b.font || a.x + (i ? dx : 0) != b.x || a.y != b.y ||
            a.w != b.w || a.h != b.h || a.color != b.color || a.offset != b.offset ||
            a.length != b.length || a.extra != b.extra || a.inkX != b.inkX || a.inkY != b.inkY ||
            a.inkW != b.inkW || a.inkH != b.inkH || b.offset + b.length > after.used)
            return 0;
        if (b.kind == Rect || b.kind == Rounded || b.kind == Line || b.kind == Bitmap ||
            (b.kind == Text && b.font <= Brand) ||
            (b.kind == CatalogIcon && after.resourceRevision))
            continue;
        return 0;
    }
    return dx;
}

// Preserve only the smaller part of the frame. An opaque first operation
// makes the entire paint clip independent of the old contents of its buffer.
bool preparePixels(const FlintRender::Scene &scene, Bounds &clip) {
    const auto copy = [](Bounds region, int dx = 0) {
        if (!region.w || !region.h)
            return;
        for (int y = region.y; y < region.y + region.h; ++y) {
            const int offset = y * Width + region.x;
            std::memcpy(
                prior.get() + offset + dx, pixels.get() + offset, region.w * sizeof(uint16_t));
        }
    };
    if (area(clip) <= Width * Height / 2 || !solidBackground(scene)) {
        copy(clip);
        return false;
    }
    const int dx = horizontalShift(scratch.previous, scene);
    if (dx) {
        const int exposed = dx > 0 ? dx : -dx;
        copy({std::max(0, -dx), 0, Width - exposed, Height}, dx);
        clip = {dx > 0 ? 0 : Width - exposed, 0, exposed, Height};
    } else {
        const int right = clip.x + clip.w, bottom = clip.y + clip.h;
        copy({0, 0, Width, clip.y});
        copy({0, bottom, Width, Height - bottom});
        copy({0, clip.y, clip.x, clip.h});
        copy({right, clip.y, Width - right, clip.h});
    }
    pixels.swap(prior);
    return dx != 0;
}

// Find the outermost changed pixels of a horizontal band. Compare only the
// columns not yet covered. Dense changes usually finish on the first row.
Bounds changedBand(Bounds band) {
    int left = band.w, right = 0;
    for (int y = band.y; y < band.y + band.h; ++y) {
        const int offset = y * Width + band.x;
        const auto *before = prior.get() + offset, *after = pixels.get() + offset;
        if (left && std::memcmp(before, after, left * sizeof(uint16_t))) {
            int x = 0;
            while (x < left && before[x] == after[x])
                ++x;
            left = x;
        }
        if (left == band.w)
            continue;
        if (right < band.w &&
            std::memcmp(before + right, after + right, (band.w - right) * sizeof(uint16_t))) {
            int x = band.w;
            while (x > right && before[x - 1] == after[x - 1])
                --x;
            right = x;
        }
        if (left == 0 && right == band.w)
            break;
    }
    return {band.x + left, band.y, std::max(0, right - left), band.h};
}

Windows planWindows(Bounds dirty) {
    // Five transfers per CASET/RASET/RAMWR. Allow ~205 us per extra window
    // at 40 MHz, and require at least 20% savings to justify fragmentation.
    constexpr int windowCost = 512;
    Windows plan;
    int cost = 0;
    for (int y = dirty.y; y < dirty.y + dirty.h; y += FullRows) {
        auto band = changedBand({dirty.x, y, dirty.w, std::min(FullRows, dirty.y + dirty.h - y)});
        if (!band.w)
            continue;
        if (plan.count) {
            const auto last = plan.regions[plan.count - 1];
            const int left = std::min(last.x, band.x);
            const int right = std::max(last.x + last.w, band.x + band.w);
            const Bounds merged{left, last.y, right - left, band.y + band.h - last.y};
            if (area(merged) <= area(last) + area(band) + windowCost) {
                cost -= area(last);
                --plan.count;
                band = merged;
            } else
                cost += windowCost;
        }
        cost += area(band);
        if (plan.count == plan.regions.size() || cost * 5 >= area(dirty) * 4)
            return {{dirty}, 1};
        plan.regions[plan.count++] = band;
    }
    return plan;
}

uint16_t *beginRows() {
    havePrevious = false;
    // Default initialization intentionally leaves the row uninitialized. Every
    // transmitted pixel is filled or copied before use; no heap allocation occurs.
    auto *row = ::new (static_cast<void *>(&scratch.row))
        std::array<uint16_t, flint::modules::St7789::MaxTransferPixels>;
    return row->data();
}

bool check(esp_err_t error) {
    if (error == ESP_OK)
        return true;
    ESP_LOGE("display", "%s", esp_err_to_name(error));
    ++errors;
    havePrevious = false;
    return false;
}

// Controller initialization and the first visible frame are separate milestones.
// Only a complete background, scene or recovery frame can enable the display.
bool enableAfterFrame() {
    if (!displayEnabled)
        displayEnabled = check(panel.displayOn());
    return displayEnabled;
}

bool fillBackground() {
    auto *dmaRow = beginRows();
    std::fill_n(dmaRow, Width * FullRows, FlintRender::swap(Background));
    if (!check(panel.setWindow(0, 0, Width, Height)))
        return false;
    for (int y = 0; y < Height; y += FullRows) {
        const int rows = std::min(FullRows, Height - y);
        if (!check(panel.writePixels({dmaRow, size_t(Width * rows)})))
            return false;
    }
    return true;
}

// Built-in SDK glyphs live in flash; no package, Core, or full framebuffer is needed.
void recoveryTextStripe(
    FlintRender::Canvas &stripe, int y, const char *text, int top, int bottom, uint16_t color) {
    const auto *font = FlintRender::fontData(FlintRender::Body);
    const int ascent = FlintRender::be32(font + 16);
    const int lineHeight = ascent + FlintRender::be32(font + 20);
    int x = 20, baseline = top + ascent;
    const auto *bytes = reinterpret_cast<const uint8_t *>(text);
    const size_t length = std::strlen(text);
    for (size_t cursor = 0; cursor < length && baseline + lineHeight - ascent <= bottom;) {
        const size_t start = cursor;
        const auto cp = FlintRender::nextCodepoint(bytes, length, cursor);
        if (cp == '\n') {
            x = 20;
            baseline += lineHeight;
            continue;
        }
        const auto glyph = FlintRender::glyph(FlintRender::Body, cp);
        if (x + glyph.advance > Width - 20) {
            x = 20;
            baseline += lineHeight;
        }
        if (baseline + lineHeight - ascent > bottom)
            break;
        stripe.label(
            x, baseline - y, bytes + start, cursor - start, color, FlintRender::Body, false);
        x += glyph.advance;
    }
}
} // namespace

void displayBegin() {
    havePrevious = false;
    displayEnabled = false;
    pixels.reset();
    prior.reset();
    if (!check(panel.begin()))
        return;
    if (fillBackground())
        enableAfterFrame();
#if FLINT_HAS_BACKLIGHT
    check(deviceBacklight(100));
#endif
    // Prefer PSRAM when present. DMA staging always remains internal.
    pixels.reset(static_cast<uint16_t *>(
        heap_caps_malloc(Width * Height * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)));
    if (pixels)
        prior.reset(static_cast<uint16_t *>(
            heap_caps_malloc(Width * Height * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)));
    else
        pixels.reset(static_cast<uint16_t *>(
            heap_caps_malloc(Width * Height * 2, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)));
    if (!pixels)
        displayRecovery("Framebuffer unavailable");
}

void displayScene(flint::Core &core, const FlintRender::Scene &scene) {
    if (scene.width != Width || scene.height != Height) {
        displayRecovery("Unsupported canvas size");
        return;
    }
    if (!pixels || !panel.ready())
        return;
    const auto dirty = havePrevious ? FlintRender::dirty(scratch.previous, scene)
                                    : FlintRender::Bounds{0, 0, Width, Height};
    if (dirty.w <= 0 || dirty.h <= 0)
        return;
    const auto prepareStart = esp_timer_get_time();
    const bool compare = havePrevious && prior && area(dirty) > 4096;
    auto clip = dirty;
    const bool shifted = compare && preparePixels(scene, clip);
    FlintRender::Canvas canvas(pixels.get(), Width, Height, true);
    canvas.clip = clip;
    const auto rasterStart = esp_timer_get_time();
    core.paint(scene, canvas);
    maxRasterUs = std::max(maxRasterUs, uint64_t(esp_timer_get_time() - rasterStart));
    ++frames;
    const auto planStart = esp_timer_get_time();
    const auto plan = compare ? planWindows(dirty) : Windows{{dirty}, 1};
    uint64_t spiUs = 0, copyUs = (rasterStart - prepareStart) + (esp_timer_get_time() - planStart);
    auto *dmaRow = beginRows();
    for (size_t i = 0; i < plan.count; ++i) {
        const auto window = plan.regions[i];
        auto spiStart = esp_timer_get_time();
        if (!check(panel.setWindow(window.x, window.y, window.w, window.h))) {
            displayRecovery("Display transfer failed");
            return;
        }
        spiUs += esp_timer_get_time() - spiStart;
        const int maxRows = stripeRows(window.w);
        for (int y = window.y; y < window.y + window.h;) {
            const auto copyStart = esp_timer_get_time();
            const int rows = std::min(maxRows, window.y + window.h - y);
            if (window.w == Width)
                std::memcpy(dmaRow, pixels.get() + y * Width, rows * Width * 2);
            else
                for (int row = 0; row < rows; ++row)
                    std::memcpy(dmaRow + row * window.w,
                        pixels.get() + (y + row) * Width + window.x, window.w * 2);
            copyUs += esp_timer_get_time() - copyStart;
            spiStart = esp_timer_get_time();
            if (!check(panel.writePixels({dmaRow, size_t(window.w * rows)}))) {
                displayRecovery("Display transfer failed");
                return;
            }
            spiUs += esp_timer_get_time() - spiStart;
            transferredPixels += window.w * rows;
            y += rows;
            ++pixelTransfers;
        }
    }
    totalCopyUs += copyUs;
    totalSpiUs += spiUs;
    maxCopyUs = std::max(maxCopyUs, copyUs);
    maxSpiUs = std::max(maxSpiUs, spiUs);
    if (!enableAfterFrame())
        return;
    std::construct_at(&scratch.previous, scene);
    havePrevious = true;
    shiftedFrames += shifted;
}

void displayRecovery(const char *message) {
    ++recoveries;
    havePrevious = false;
    if (!panel.ready() || !check(panel.setWindow(0, 0, Width, Height)))
        return;
    auto *dmaRow = beginRows();
    for (int y = 0; y < Height; y += FullRows) {
        const int rows = std::min(FullRows, Height - y);
        std::fill_n(dmaRow, Width * rows, FlintRender::swap(Background));
        FlintRender::Canvas stripe(dmaRow, Width, rows, true);
        recoveryTextStripe(stripe, y, "Recovery", 24, 55, Accent);
        recoveryTextStripe(stripe, y, message ? message : "", 74, 163, RecoveryColor);
        recoveryTextStripe(stripe, y, "Connect USB", 180, 208, Accent);
        recoveryTextStripe(stripe, y, "Open Flare to recover", 207, 238, RecoveryColor);
        if (!check(panel.writePixels({dmaRow, size_t(Width * rows)})))
            return;
    }
    enableAfterFrame();
}

void displayDiagnostics(flint::Values &values) {
    values["display_frames"] = std::to_string(frames);
    values["display_shifted"] = std::to_string(shiftedFrames);
    values["display_errors"] = std::to_string(errors);
    values["display_recoveries"] = std::to_string(recoveries);
    values["raster_max_us"] = std::to_string(maxRasterUs);
    values["copy_max_us"] = std::to_string(maxCopyUs);
    values["spi_max_us"] = std::to_string(maxSpiUs);
    values["copy_total_us"] = std::to_string(totalCopyUs);
    values["spi_total_us"] = std::to_string(totalSpiUs);
    values["display_pixels"] = std::to_string(transferredPixels);
    values["display_transfers"] = std::to_string(pixelTransfers);
}
