#include "display/display.h"
#include "board/device_config.h"
#if FLINT_HAS_BACKLIGHT
#include "hardware/peripherals.h"
#endif
#ifdef ESP_PLATFORM
#include "soc/soc.h"
#endif
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "st7789.h"
#include <algorithm>
#include <array>
#include <cstdlib>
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
// Optional PSRAM scratch. Holds either the old dirty area for comparison or
// the newly exposed edge of a horizontal shift.
std::unique_ptr<uint16_t, PixelDeleter> prior;
// The old scene is consumed before any transfer starts. Reuse its storage for
// the DMA stripe, then reconstruct the scene only after the complete frame succeeds.
// This stays internal and available to recovery even without a framebuffer.
union DisplayScratch {
    FlintRender::Scene previous;
    alignas(4) std::array<uint16_t, flint::modules::St7789::MaxTransferPixels> row;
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
// ESP32-S3 maps ordinary BSS to internal DRAM. DMA_ATTR would force
// this zero-filled stripe into the loadable .dram1 input section.
#ifdef ESP_PLATFORM
static_assert(SOC_DRAM_LOW >= SOC_DMA_LOW && SOC_DRAM_HIGH <= SOC_DMA_HIGH);
#endif
constinit DisplayScratch scratch{.row = {}};
bool havePrevious = false;
bool displayEnabled = false;
bool recovery{}, lightReady{}, bootFrameReady{};
unsigned brightness = 100, dimStep{};
uint64_t frames{}, shiftedFrames{}, recoveries{}, errors{}, maxRasterUs{}, maxCopyUs{}, maxSpiUs{};
uint64_t totalCopyUs{}, totalSpiUs{}, transferredPixels{}, pixelTransfers{};

using FlintRender::Bounds;
struct Windows {
    static constexpr size_t Limit = 8;
    std::array<Bounds, Limit + 1> regions{}; // One pending band while choosing a merge.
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

// A moving scene keeps its background fixed. On commit the opaque menu
// survives as an unchanged suffix, with its data rebased past the clock.
bool matchesLayer(const FlintRender::Scene &before, const FlintRender::Scene &after, int dx) {
    using namespace FlintRender;
    if (!before.valid || before.width != after.width || before.height != after.height ||
        before.resourceRevision != after.resourceRevision || before.count > MaxOps ||
        before.used > MaxData || before.count < after.count || before.used < after.used)
        return false;
    const int first = before.count - after.count, base = before.used - after.used;
    if (std::memcmp(before.data + base, after.data, after.used))
        return false;
    for (int i = 0; i < after.count; ++i) {
        const auto &a = before.ops[first + i], &b = after.ops[i];
        if (a.kind != b.kind || a.font != b.font || a.x + (i ? dx : 0) != b.x || a.y != b.y ||
            a.w != b.w || a.h != b.h || a.color != b.color || a.offset != base + b.offset ||
            a.length != b.length || a.extra != b.extra || a.inkX != b.inkX || a.inkY != b.inkY ||
            a.inkW != b.inkW || a.inkH != b.inkH || b.offset + b.length > after.used)
            return false;
        if (b.kind == Rect || b.kind == Rounded || b.kind == Line ||
            (b.kind == Bitmap && b.length == 32) || (b.kind == Text && b.font <= Brand) ||
            (b.kind == CatalogIcon && after.resourceRevision))
            continue;
        return false;
    }
    return true;
}

int horizontalShift(const FlintRender::Scene &before, const FlintRender::Scene &after) {
    if (after.count < 2 || before.count != after.count || before.used != after.used)
        return 0;
    const int dx = after.ops[1].x - before.ops[1].x;
    return dx && dx >= -Width / 2 && dx <= Width / 2 && matchesLayer(before, after, dx) ? dx : 0;
}

Bounds frameDirty(const FlintRender::Scene &before, const FlintRender::Scene &after) {
    if (before.count <= after.count || !solidBackground(after) || !matchesLayer(before, after, 0))
        return FlintRender::dirty(before, after);
    // Still paint every catalog icon so file checks and I/O error recovery run.
    int left = Width, top = Height, right = 0, bottom = 0;
    for (int i = 0; i < after.count; ++i) {
        const auto &op = after.ops[i];
        if (op.kind != FlintRender::CatalogIcon)
            continue;
        if (op.w != flint::IconSize || op.h != flint::IconSize || op.x < 0 || op.y < 0 ||
            op.x + op.w > Width || op.y + op.h > Height)
            return {0, 0, Width, Height};
        left = std::min(left, int(op.x));
        top = std::min(top, int(op.y));
        right = std::max(right, op.x + op.w);
        bottom = std::max(bottom, op.y + op.h);
    }
    return right ? Bounds{left, top, right - left, bottom - top} : Bounds{};
}

// On a slide, paint just the exposed edge into prior and return the signed shift.
// Otherwise preserve the smaller part of the frame. An opaque first operation
// makes the entire paint clip independent of the old contents of its buffer.
int preparePixels(const FlintRender::Scene &scene, Bounds &clip) {
    const auto copy = [](Bounds region) {
        if (!region.w || !region.h)
            return;
        for (int y = region.y; y < region.y + region.h; ++y) {
            const int offset = y * Width + region.x;
            std::memcpy(prior.get() + offset, pixels.get() + offset, region.w * sizeof(uint16_t));
        }
    };
    if (area(clip) <= Width * Height / 2 || !solidBackground(scene)) {
        copy(clip);
        return 0;
    }
    const int dx = horizontalShift(scratch.previous, scene);
    if (dx) {
        const int exposed = dx > 0 ? dx : -dx;
        clip = {dx > 0 ? 0 : Width - exposed, 0, exposed, Height};
        return dx;
    }
    const int right = clip.x + clip.w, bottom = clip.y + clip.h;
    copy({0, 0, Width, clip.y});
    copy({0, bottom, Width, Height - bottom});
    copy({0, clip.y, clip.x, clip.h});
    copy({right, clip.y, Width - right, clip.h});
    pixels.swap(prior);
    return 0;
}

// Find the outermost changed pixels of a horizontal band. Compare only the
// columns not yet covered. Dense changes usually finish on the first row.
Bounds changedBand(Bounds band, const uint16_t *previous, const uint16_t *next) {
    int left = band.w, right = 0;
    for (int y = 0; y < band.h; ++y) {
        const int offset = y * Width + band.x;
        const auto *before = previous + offset, *after = next + offset;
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

void shiftRows(
    int height, int dx, const uint16_t *frame, const uint16_t *edgePixels, uint16_t *rows) {
    // A horizontal shift never reads a different row. Assemble the whole band
    // before updating any of its source pixels.
    const int width = dx > 0 ? dx : -dx;
    const int edge = dx > 0 ? 0 : Width - width;
    const int from = std::max(0, -dx), to = std::max(0, dx);
    for (int y = 0; y < height; ++y) {
        const int offset = y * Width;
        std::memcpy(rows + offset + to, frame + offset + from, (Width - width) * sizeof(uint16_t));
        std::memcpy(rows + offset + edge, edgePixels + offset + edge, width * sizeof(uint16_t));
    }
}

Bounds updateShifted(Bounds band, uint16_t *frame, const uint16_t *rows) {
    const auto changed = changedBand(band, frame, rows);
    if (changed.w) {
        for (int y = 0; y < band.h; ++y) {
            const int offset = y * Width + changed.x;
            std::memcpy(frame + offset, rows + offset, changed.w * sizeof(uint16_t));
        }
    }
    return changed;
}

// Five transfers per CASET/RASET/RAMWR. Allow ~205 us per extra window at 40 MHz.
constexpr int WindowCost = 512;

// A ninth span forces a merge. Once all bands are in, merge only when the
// extra pixels cost less than another window. Unsplit bands stay in Y order.
bool mergeCheapest(Windows &plan, bool split) {
    int least = Width * Height + 1;
    size_t first = 0, second = 0;
    Bounds combined{};
    for (size_t j = 1; j < plan.count; ++j) {
        const auto b = plan.regions[j];
        for (size_t i = split ? 0 : j - 1; i < j; ++i) {
            const auto a = plan.regions[i];
            const int left = std::min(a.x, b.x), right = std::max(a.x + a.w, b.x + b.w);
            const int top = std::min(a.y, b.y), bottom = std::max(a.y + a.h, b.y + b.h);
            const Bounds joined{left, top, right - left, bottom - top};
            const int extra = area(joined) - area(a) - area(b);
            if (extra < least) {
                least = extra;
                first = i;
                second = j;
                combined = joined;
            }
        }
    }
    if (!second || (least > WindowCost && plan.count <= Windows::Limit))
        return false;
    plan.regions[first] = combined;
    for (size_t i = second + 1; i < plan.count; ++i)
        plan.regions[i - 1] = plan.regions[i];
    --plan.count;
    return true;
}

void appendBand(Windows &plan, Bounds band, bool split, bool joinAdjacent) {
    if (!band.w)
        return;
    for (size_t i = plan.count; i; --i) {
        auto &last = plan.regions[i - 1];
        if (last.y + last.h == band.y) {
            if (last.x == band.x && last.w == band.w) {
                last.h += band.h;
                return;
            }
            // Join cheap adjacent slices before the bounded planner compares all pairs.
            if (joinAdjacent) {
                const int left = std::min(last.x, band.x);
                const int w = std::max(last.x + last.w, band.x + band.w) - left;
                const int extra = (w - last.w) * last.h + (w - band.w) * band.h;
                if (extra <= WindowCost / 2) {
                    last = {left, last.y, w, last.h + band.h};
                    return;
                }
            }
        }
        if (!split)
            break;
    }
    plan.regions[plan.count++] = band;
    if (plan.count > Windows::Limit)
        mergeCheapest(plan, split);
}

Windows planWindows(Bounds dirty, int dx, uint16_t *rows) {
    const bool split = dirty.w >= Width * 3 / 4;
    Windows plan;
    // Finer slices on wide slides separate moving edges, icons and labels.
    // Each column is compared once, using the same band of internal memory.
    const bool sliding = dx && split;
    const int columns = sliding ? 5 : split ? 3 : 1;
    const int side = sliding ? dirty.w / 5 : (dirty.w / 3) & ~7;
    const int rowsPerBand = sliding ? std::min(4, FullRows) : FullRows;
    for (int y = dirty.y; y < dirty.y + dirty.h; y += rowsPerBand) {
        const int h = std::min(rowsPerBand, dirty.y + dirty.h - y);
        auto *frame = pixels.get() + y * Width;
        const auto *other = prior.get() + y * Width;
        if (dx)
            shiftRows(h, dx, frame, other, rows);
        int x = dirty.x;
        for (int part = 0; part < columns; ++part) {
            // Assign any remainder to the centre column.
            const int w = part == columns / 2 ? dirty.w - (columns - 1) * side : side;
            const Bounds band{x, y, w, h};
            const auto changed =
                dx ? updateShifted(band, frame, rows) : changedBand(band, other, frame);
            // Keep a moving panel edge narrow, even when a wider label ends just above it.
            const bool edge = changed.w == std::abs(dx) &&
                (changed.x == dirty.x || changed.x + changed.w == dirty.x + dirty.w);
            appendBand(plan, changed, split, sliding && !edge);
            x += w;
        }
    }
    while (mergeCheapest(plan, split)) {
    }
    // Estimate pixel-write overhead once per final window. Narrower odd widths
    // can fit fewer aligned rows per DMA transfer than the original rectangle.
    const auto transferCost = [](Bounds window) {
        const int rows = stripeRows(window.w);
        const int writes = (window.h + rows - 1) / rows;
        return area(window) + writes * (WindowCost / 5);
    };
    int cost = 0;
    for (size_t i = 0; i < plan.count; ++i)
        cost += transferCost(plan.regions[i]) + (i ? WindowCost : 0);
    if (cost >= transferCost(dirty)) {
        plan.regions[0] = dirty;
        plan.count = 1;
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

unsigned level(unsigned percent, unsigned step) {
    // A quadratic ease-out with a nonzero final slope. Use the original request
    // on every step so that rounding and skipped wakes cannot accumulate.
    constexpr unsigned n = DisplayDimSteps, scale = 2 * n * n;
    const auto target = std::clamp(percent / 4, 1u, 10u);
    const auto progress = step * (3 * n - step);
    return percent - ((percent - target) * progress + scale - 1) / scale;
}

bool applyBrightness(unsigned percent, unsigned step) {
    const auto requested = level(percent, step);
    if (lightReady && requested == level(brightness, dimStep))
        return true;
#if FLINT_HAS_BACKLIGHT
    lightReady = check(deviceBacklight(requested));
#else
    lightReady = true;
#endif
    return lightReady;
}

// Only a complete background, scene or recovery frame can enable either output.
bool enableAfterFrame(bool bootFrame = false) {
    if (!lightReady)
        dimStep = 0;
    if (!displayEnabled)
        displayEnabled = check(panel.displayOn());
    // appSetup fills GRAM before Core loads the user's brightness policy.
    bootFrameReady = bootFrame && displayEnabled && FLINT_HAS_BACKLIGHT;
    return displayEnabled && (bootFrameReady || lightReady || applyBrightness(brightness, dimStep));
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
void drawRecovery(const char *message, bool bootFrame) {
    bootFrameReady = false;
    recovery = true;
    if (dimStep) {
        dimStep = 0;
        lightReady = false;
    }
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
    enableAfterFrame(bootFrame);
}
} // namespace

flint::Error displayBrightness(unsigned percent) {
    if (!percent || percent > 100)
        return flint::Error::invalid_argument;
    if (!panel.ready())
        return flint::Error::source_unavailable;
    if (bootFrameReady) {
        bootFrameReady = false;
        // Keep the first resolved target for the frame retry if PWM fails.
        brightness = percent;
        return applyBrightness(percent, 0) ? flint::Error::ok : flint::Error::source_unavailable;
    }
    // Never light a pending wake from a settings callback. The owner enables
    // PWM after a complete frame, including a retry of a failed first frame.
    // Core retains the last accepted request on failure. Match that decision
    // even if the user reverts the setting before Core's next attempt.
    if (displayEnabled && lightReady && !applyBrightness(percent, dimStep))
        return flint::Error::source_unavailable;
    brightness = percent;
    return flint::Error::ok;
}

bool displayVisible() {
    return displayEnabled && lightReady;
}
bool displayInRecovery() {
    return recovery || !pixels || !panel.ready();
}

bool displayDim(unsigned step) {
    if (step > DisplayDimSteps)
        return false;
    if (step == dimStep)
        return true;
    if (!displayVisible() || !applyBrightness(brightness, step))
        return false;
    dimStep = step;
    return true;
}

unsigned displayNextDimStep() {
    const auto current = level(brightness, dimStep);
    auto next = dimStep + 1;
    while (next <= DisplayDimSteps && level(brightness, next) == current)
        ++next;
    return next;
}

bool displayOff() {
    bootFrameReady = false;
    havePrevious = false;
    dimStep = 0;
    lightReady = false;
#if FLINT_HAS_BACKLIGHT
    if (!check(deviceBacklight(0)))
        return false;
#endif
    displayEnabled = false;
    return check(panel.displayOff());
}

bool displaySafeStartPrompt() {
    if (!bootFrameReady || displayInRecovery() || !check(panel.setWindow(0, 0, Width, Height)))
        return false;
    bootFrameReady = false; // A partial prompt must stay dark on a failed transfer.
    auto *row = beginRows();
    for (int y = 0; y < Height; y += FullRows) {
        const int rows = std::min(FullRows, Height - y);
        std::fill_n(row, Width * rows, FlintRender::swap(Background));
        FlintRender::Canvas stripe(row, Width, rows, true);
        const auto line = [&](int baseline, const char *text, uint16_t color) {
            stripe.label(Width / 2, baseline - y, reinterpret_cast<const uint8_t *>(text),
                std::strlen(text), color, FlintRender::Body, true);
        };
        line(32, "Safe mode?", Accent);
        line(57, "You have 5 seconds", RecoveryColor);
        line(81, "Release PWR", RecoveryColor);
        line(105, "then tap it once", RecoveryColor);
        line(140, "Безопасный режим?", Accent);
        line(165, "У вас 5 секунд", RecoveryColor);
        line(189, "Отпустите PWR", RecoveryColor);
        line(213, "и коротко нажмите", RecoveryColor);
        if (!check(panel.writePixels({row, size_t(Width * rows)})))
            return false;
    }
    bootFrameReady = true;
    return displayBrightness(10) == flint::Error::ok;
}

void displayBegin() {
    havePrevious = false;
    displayEnabled = recovery = lightReady = bootFrameReady = false;
    dimStep = 0;
    brightness = 100;
    pixels.reset();
    prior.reset();
    if (!check(panel.begin()))
        return;
    if (fillBackground())
        enableAfterFrame(true);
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
        drawRecovery("Framebuffer unavailable", true);
}

void displayScene(flint::Core &core, const FlintRender::Scene &scene) {
    const auto failed = [&](const char *reason = nullptr) {
        core.notifyFrameFailed();
        if (reason)
            displayRecovery(reason);
    };
    if (core.brightnessRestorePending() || !panel.ready())
        return failed();
    if (!scene.valid)
        return failed("Scene unavailable");
    if (scene.width != Width || scene.height != Height)
        return failed("Unsupported canvas size");
    if (!pixels) {
        // A failed boot SPI/PWM transfer can leave the recovery screen dark.
        return failed(displayVisible() ? nullptr : "Framebuffer unavailable");
    }
    // A reopened prompt can be pixel-identical to a cancelled one. Give each
    // pending page its own complete transfer, even with a comparison buffer.
    const bool acknowledge = core.frameAcknowledgementPending();
    const bool reuse = havePrevious && !acknowledge;
    const auto dirty = reuse ? frameDirty(scratch.previous, scene) : Bounds{0, 0, Width, Height};
    if (dirty.w <= 0 || dirty.h <= 0) {
        if (havePrevious && scratch.previous.count != scene.count)
            scratch.previous = scene;
        return;
    }
    const auto prepareStart = esp_timer_get_time();
    const bool compare =
        reuse && prior && (area(dirty) > 4096 || scratch.previous.count != scene.count);
    auto clip = dirty;
    const int dx = compare ? preparePixels(scene, clip) : 0;
    const bool shifted = dx != 0;
    FlintRender::Canvas canvas(shifted ? prior.get() : pixels.get(), Width, Height, true);
    canvas.clip = clip;
    const auto rasterStart = esp_timer_get_time();
    core.paint(scene, canvas);
    maxRasterUs = std::max(maxRasterUs, uint64_t(esp_timer_get_time() - rasterStart));
    ++frames;
    const auto planStart = esp_timer_get_time();
    auto *dmaRow = beginRows();
    const auto plan = compare ? planWindows(dirty, dx, dmaRow) : Windows{{dirty}, 1};
    uint64_t spiUs = 0, copyUs = (rasterStart - prepareStart) + (esp_timer_get_time() - planStart);
    for (size_t i = 0; i < plan.count; ++i) {
        const auto window = plan.regions[i];
        auto spiStart = esp_timer_get_time();
        if (!check(panel.setWindow(window.x, window.y, window.w, window.h)))
            return failed("Display transfer failed");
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
            if (!check(panel.writePixels({dmaRow, size_t(window.w * rows)})))
                return failed("Display transfer failed");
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
        return failed();
    recovery = false;
    std::construct_at(&scratch.previous, scene);
    havePrevious = true;
    shiftedFrames += shifted;
    if (acknowledge)
        core.notifyFramePresented(scene);
}

void displayRecovery(const char *message) {
    drawRecovery(message, false);
}

void displayDiagnostics(flint::Values &values) {
    values["display_state"] = !panel.ready() ? "unavailable"
        : !displayEnabled                    ? "off"
        : !lightReady                        ? "unlit"
        : recovery                           ? "recovery"
        : dimStep                            ? "dim"
                                             : "on";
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
