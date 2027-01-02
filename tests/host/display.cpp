#include "display/display.h"
#include "board/device_background.h"
#include "board/device_config.h"
#include "display/idle.h"
#include "driver/gpio.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "hardware/button_state.h"
#include "hardware/touch_records.h"
#include "input/touch_state.h"
#include "hardware/peripherals.h"
#include "modules/st7789/st7789.h"
#include <array>
#include <chrono>
#include <climits>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <flint/sensor_simulation.h>
#include <iostream>
#include <stdexcept>
#include <string_view>
#include <vector>

#define CHECK(condition)                                                                           \
    do {                                                                                           \
        if (!(condition))                                                                          \
            throw std::runtime_error(#condition);                                                  \
    } while (false)

namespace {
struct Transfer {
    bool data;
    std::vector<uint8_t> bytes;
    bool operator==(const Transfer &) const = default;
};
struct Fake {
    bool bus{}, dc{}, failAllocation{}, noPsram{}, failBus{}, failDevice{};
    bool failBacklight{};
    uint64_t ioTime{};
    unsigned light{};
    std::vector<unsigned> backlightLevels;
    int backlightCalls{}, backlightAtTransfer{};
    int failTransfer{}, attempts{}, allocations{}, failAllocationAt{}, frees{}, busFrees{},
        deviceRemovals{};
    int command{}, x0{}, x1{}, y0{}, y1{}, x{}, y{};
    size_t pixelBytes{}, pixelWrites{};
    const void *stripe{};
    spi_bus_config_t busConfig{};
    spi_device_interface_config_t deviceConfig{};
    std::vector<Transfer> transfers;
    std::vector<unsigned> delays, resetLevels;
    std::array<uint16_t, 280 * 240> gram{};
};
Fake &fake() {
    // Outlive firmware singletons whose destructors release the simulated bus.
    static auto *state = new Fake;
    return *state;
}
void clearTransfers() {
    auto &s = fake();
    s.transfers.clear();
    s.attempts = 0;
    s.pixelBytes = 0;
    s.pixelWrites = 0;
}
const Transfer &commandData(uint8_t command) {
    const auto &transfers = fake().transfers;
    for (size_t i = 0; i + 1 < transfers.size(); ++i)
        if (!transfers[i].data && transfers[i].bytes == std::vector<uint8_t>{command})
            return transfers[i + 1];
    throw std::runtime_error("command not found");
}
bool hasCommand(uint8_t command) {
    for (const auto &transfer : fake().transfers)
        if (!transfer.data && transfer.bytes == std::vector<uint8_t>{command})
            return true;
    return false;
}
void driverTests() {
    auto &s = fake();
    const std::vector<Transfer> init{{false, {0x01}}, {false, {0x11}}, {false, {0x13}},
        {false, {0x21}}, {false, {0x3a}}, {true, {0x55}}, {false, {0x36}}, {true, {0x70}}};
    {
        flint::modules::St7789 panel;
        CHECK(panel.setWindow(0, 0, 1, 1) == ESP_ERR_INVALID_STATE);
        CHECK(panel.begin() == ESP_OK);
        CHECK(s.busConfig.mosi_io_num == 7 && s.busConfig.sclk_io_num == 6);
        CHECK(s.busConfig.miso_io_num == -1 && s.busConfig.max_transfer_sz == 3360);
        CHECK(s.deviceConfig.spics_io_num == 5 && s.deviceConfig.clock_speed_hz == 40000000);
        CHECK(s.deviceConfig.flags == SPI_DEVICE_HALFDUPLEX);
        CHECK(s.resetLevels == (std::vector<unsigned>{0, 1}));
        CHECK(s.delays == (std::vector<unsigned>{8, 64, 150, 255, 10}));
        CHECK(s.transfers == init);
        const auto attempts = s.attempts;
        CHECK(panel.begin() == ESP_OK && s.attempts == attempts);
        clearTransfers();
        CHECK(panel.setWindow(0, 0, 280, 240) == ESP_OK);
        CHECK(commandData(0x2a).bytes == (std::vector<uint8_t>{0, 20, 1, 43}));
        CHECK(commandData(0x2b).bytes == (std::vector<uint8_t>{0, 0, 0, 239}));
        CHECK(panel.displayOn() == ESP_ERR_INVALID_STATE);
        CHECK(panel.displayOff() == ESP_ERR_INVALID_STATE);
        CHECK(panel.setWindow(279, 239, 1, 1) == ESP_OK);
        alignas(4) const uint16_t pixel[]{FlintRender::swap(0xf800)};
        CHECK(panel.writePixels(pixel) == ESP_OK);
        CHECK(s.gram.back() == 0xf800);
        CHECK(panel.writePixels(pixel) == ESP_ERR_INVALID_STATE);
        CHECK(panel.displayOn() == ESP_OK);
        CHECK(panel.setWindow(-1, 0, 1, 1) == ESP_ERR_INVALID_ARG);
        CHECK(panel.setWindow(0, 0, 0, 1) == ESP_ERR_INVALID_ARG);
        CHECK(panel.setWindow(INT_MAX, 0, 1, 1) == ESP_ERR_INVALID_ARG);
        CHECK(panel.setWindow(1, 1, INT_MAX, 1) == ESP_ERR_INVALID_ARG);
        CHECK(panel.setWindow(279, 239, 2, 1) == ESP_ERR_INVALID_ARG);
        CHECK(panel.setWindow(279, 239, 1, 2) == ESP_ERR_INVALID_ARG);
        CHECK(panel.setWindow(0, 0, 280, 240) == ESP_OK);
        alignas(4) const uint16_t oversized[flint::modules::St7789::MaxTransferPixels + 1]{};
        CHECK(panel.writePixels(oversized) == ESP_ERR_INVALID_ARG);
        CHECK(panel.setWindow(0, 0, 1, 1) == ESP_OK);
        CHECK(panel.writePixels({}) == ESP_ERR_INVALID_ARG);
        alignas(4) const uint16_t tooMany[2]{};
        CHECK(panel.writePixels(tooMany) == ESP_ERR_INVALID_ARG);
        s.failTransfer = s.attempts + 1;
        CHECK(panel.writePixels(pixel) == ESP_FAIL);
        CHECK(panel.writePixels(pixel) == ESP_ERR_INVALID_STATE);
        s.failTransfer = 0;
    }
    CHECK(!s.bus && s.busFrees == 1 && s.deviceRemovals == 1);
    for (int attempt = 1; attempt <= int(init.size()); ++attempt) {
        clearTransfers();
        s.failTransfer = attempt;
        flint::modules::St7789 panel;
        CHECK(panel.begin() == ESP_FAIL);
        CHECK(!panel.ready() && !s.bus);
        s.failTransfer = 0;
        CHECK(panel.begin() == ESP_OK);
    }
    CHECK(!s.bus);
    s.failBus = true;
    const int frees = s.busFrees;
    {
        flint::modules::St7789 panel;
        CHECK(panel.begin() == ESP_FAIL);
    }
    CHECK(s.busFrees == frees);
    s.failBus = false;
    s.failDevice = true;
    {
        flint::modules::St7789 panel;
        CHECK(panel.begin() == ESP_FAIL);
    }
    CHECK(s.busFrees == frees + 1 && !s.bus);
    s.failDevice = false;
}
uint64_t shiftedFrames() {
    flint::Values values;
    displayDiagnostics(values);
    return std::stoull(values.at("display_shifted"));
}

void translate(FlintRender::Scene &scene, int dx) {
    for (int i = 1; i < scene.count; ++i)
        scene.ops[i].x += dx;
}

void shiftTests(flint::Core &core, FlintRender::Canvas &canvas,
    const std::array<uint16_t, 280 * 240> &expected) {
    auto &s = fake();
    const int allocations = s.allocations;
    FlintRender::Scene scene;
    scene.resourceRevision = 7;
    FlintRender::rect(scene, 0, 0, 280, 240, 0x0842);
    FlintRender::rect(scene, -20, 30, 85, 170, 0xf800, 18);
    FlintRender::text(scene, 29, 72, "Clock", 0xffff, FlintRender::Body, true);
    FlintRender::rect(scene, 94, 0, 280, 240, 0x2105);
    FlintRender::text(scene, 263, 62, "FlinT", 0xffff);
    std::array<uint8_t, 32> bits{};
    bits.fill(0x5a);
    FlintRender::bitmap(scene, 106, 143, bits.data(), 3, 0x07e0);
    FlintRender::Op icon;
    icon.kind = FlintRender::CatalogIcon;
    icon.x = 244;
    icon.y = 150;
    icon.w = icon.h = 48;
    icon.extra = 1;
    icon.color = 0xffff;
    CHECK(scene.add(icon));
    displayScene(core, scene);
    const auto checkMove = [&](int dx, bool reused) {
        const auto shifts = shiftedFrames();
        translate(scene, dx);
        core.paint(scene, canvas);
        clearTransfers();
        displayScene(core, scene);
        CHECK(s.gram == expected && s.allocations == allocations);
        CHECK(shiftedFrames() == shifts + reused);
    };
    // Scroll in both directions, including sub-glyph shifts and partially visible icons.
    for (int dx : {-1, -32, -41, 63, 9, 2})
        checkMove(dx, true);

    scene.data[0] = 'B';
    checkMove(15, false);
    scene.ops[0].color ^= 0xffff;
    checkMove(-15, false);
    scene.ops[1].x += 1;
    checkMove(17, false);
    scene.ops[2].inkX += 1;
    checkMove(-17, false);
    ++scene.resourceRevision; // A failed icon decode requires a fresh paint.
    checkMove(13, false);
    checkMove(-13, true);
    checkMove(145, false);
    checkMove(-145, false);
    scene.resourceRevision = 0; // Catalog icons without an invalidation signal.
    checkMove(-3, false);
    checkMove(3, false);
    scene.resourceRevision = 9;
    scene.ops[0].kind = FlintRender::Rounded; // Even a zero-radius non-Rect is excluded.
    checkMove(-4, false);
    checkMove(4, false);
    scene.ops[0].kind = FlintRender::Rect;
    checkMove(1, false);
    checkMove(-1, true);

    // A transfer failure must also invalidate the source for the next move.
    clearTransfers();
    s.failTransfer = 6;
    translate(scene, 15);
    displayScene(core, scene);
    s.failTransfer = 0;
    checkMove(-15, false);
    CHECK(s.pixelBytes == 280 * 240 * 2);
    checkMove(9, true);

    scene.ops[2].font = 4;
    checkMove(-9, false);
    checkMove(9, false);
    scene.ops[2].font = FlintRender::Body;
    scene.ops[scene.count - 1].kind = FlintRender::ResourceImage;
    scene.ops[scene.count - 1].x = 320;
    checkMove(-9, false);
    checkMove(9, false);

    // A clipped panel exposes colored pixels on the left, then the right.
    // The unaligned last band must survive reversals and later non-shifted updates.
    for (int direction : {1, -1}) {
        const int x = direction > 0 ? -14 : 58;
        FlintRender::Scene panel;
        FlintRender::rect(panel, 0, 0, 280, 240, 0x0842);
        FlintRender::rect(panel, x, 17, 236, 203, 0x2105, 11);
        FlintRender::rect(panel, x + 6, 47, 13, 120, 0x07e0);
        FlintRender::rect(panel, x + 217, 47, 13, 120, 0xf800);
        FlintRender::text(panel, x + 94, 72, "Panel", 0xffff);
        displayScene(core, panel);
        for (int step : {7, 13, -11, -4, 1, -1}) {
            const auto before = panel;
            translate(panel, direction * step);
            const auto dirty = FlintRender::dirty(before, panel);
            CHECK(dirty.w >= 210 && dirty.w < 280 && dirty.y == 17 && dirty.h == 203);
            const auto shifted = shiftedFrames();
            clearTransfers();
            displayScene(core, panel);
            core.paint(panel, canvas);
            CHECK(s.gram == expected && s.allocations == allocations);
            CHECK(shiftedFrames() == shifted + 1);
        }
        panel.ops[2].color ^= 0xffff;
        clearTransfers();
        displayScene(core, panel);
        core.paint(panel, canvas);
        CHECK(s.gram == expected && s.allocations == allocations);
    }
}

void commitTests(flint::Core &core, FlintRender::Canvas &canvas,
    const std::array<uint16_t, 280 * 240> &expected, bool dualBuffer) {
    using namespace FlintRender;
    auto &s = fake();
    const int allocations = s.allocations;
    const auto preview = [](const Scene &menu) {
        Scene combined;
        combined.resourceRevision = menu.resourceRevision;
        rect(combined, 0, 0, 280, 240, 0x1082);
        text(combined, 25, 80, "Clock", 0xff00);
        for (int i = 0; i < menu.count; ++i) {
            const auto &op = menu.ops[i];
            CHECK(combined.add(op, menu.data + op.offset, op.length));
        }
        return combined;
    };
    const auto commit = [&](const Scene &before, const Scene &menu, size_t bytes) {
        displayScene(core, before);
        core.paint(before, canvas);
        clearTransfers();
        displayScene(core, menu);
        core.paint(menu, canvas);
        CHECK(s.gram == expected && s.allocations == allocations);
        CHECK(s.pixelBytes == bytes);
    };
    Scene menu;
    rect(menu, 0, 0, 280, 240, 0x0842);
    rect(menu, 12, 56, 256, 172, 0x2105, 20);
    text(menu, 25, 100, "Apps", 0xffff);
    const auto combined = preview(menu);
    commit(combined, menu, 0);
    if (dualBuffer) {
        const auto shifts = shiftedFrames();
        translate(menu, 10);
        displayScene(core, menu);
        core.paint(menu, canvas);
        CHECK(s.gram == expected && shiftedFrames() == shifts + 1);
        translate(menu, -10);
    }

    // Even a matching preview must recheck file-backed icons. With one buffer
    // the SPI byte count also proves that the paint clip covers both icons.
    menu.resourceRevision = 7;
    Op icon;
    icon.kind = CatalogIcon;
    icon.x = 116;
    icon.w = icon.h = 48;
    icon.color = 0xffff;
    for (int y : {61, 151}) {
        icon.y = y;
        ++icon.extra;
        CHECK(menu.add(icon));
        commit(preview(menu), menu, dualBuffer ? 0 : 2 * 48 * (y + 48 - 61));
    }
    if (dualBuffer)
        return;
    const size_t full = 2 * 280 * 240;
    const auto original = preview(menu);
    auto changed = menu;
    changed.data[0] = 'B';
    commit(original, changed, full);
    changed = menu;
    changed.ops[1].x++;
    commit(original, changed, full);
    text(menu, 70, 100, "Text", 0xff00);
    changed = menu;
    changed.ops[2].offset = changed.ops[5].offset; // Same data bytes, different binding.
    commit(preview(menu), changed, full);
    changed = menu;
    ++changed.resourceRevision;
    commit(preview(menu), changed, full);
    changed.resourceRevision = 0;
    commit(preview(changed), changed, full);
    changed = menu;
    changed.ops[0].kind = Rounded;
    commit(preview(changed), changed, full);
    changed = menu;
    --changed.ops[0].w;
    commit(preview(changed), changed, full);
    changed = menu;
    changed.ops[3].x = 250;
    commit(preview(changed), changed, full);
    changed = menu;
    changed.ops[2].font = 4;
    commit(preview(changed), changed, full);
    changed = menu;
    changed.ops[3].kind = ResourceImage;
    commit(preview(changed), changed, full);
}

void idleTests(flint::Core &core, FlintRender::Canvas &canvas,
    const std::array<uint16_t, 280 * 240> &expected) {
    using namespace flint;
    auto &s = fake();
    displayBegin();
    const auto allocations = s.allocations;
    FlintRender::Scene scene;
    FlintRender::rect(scene, 0, 0, 280, 240, 0x0842);
    FlintRender::rect(scene, 31, 51, 91, 32, 0xf800);
    displayScene(core, scene);
    clearTransfers();
    firmware::DisplayIdle idle([] { return true; });
    CHECK(!idle.render(false, 0, 5, false, false, false));
    CHECK(!idle.render(false, 10000, 5, false, false, false));
    CHECK(idle.visible() && idle.nextWake() == UINT64_MAX && s.light == 100);
    CHECK(!idle.render(false, 10000, 15, true, false, false));
    CHECK(idle.nextWake() == 23000);
    CHECK(!idle.render(false, 12999, 5, true, false, false));
    CHECK(idle.nextWake() == 13000 && s.light == 100);
    CHECK(!idle.render(false, 13000, 5, true, false, false));
    CHECK(idle.nextWake() == 15000 && s.light == 10);
    CHECK(displayBrightness(20) == Error::ok && s.light == 5);
    CHECK(idle.accepts({InputKind::touch_down}));
    CHECK(!idle.render(false, 14000, 5, true, false, false));
    CHECK(s.light == 20 && idle.nextWake() == 17000);
    CHECK(!idle.render(false, 20000, 5, true, true, false)); // Stationary finger.
    CHECK(s.light == 20 && idle.nextWake() == 23000);
    CHECK(!idle.render(false, 23000, 5, true, false, false));
    CHECK(!idle.render(false, 25000, 5, true, false, false));
    CHECK(!idle.visible() && idle.nextWake() == UINT64_MAX && s.light == 0);
    CHECK(s.backlightAtTransfer == 0 && s.transfers.size() == 1 && hasCommand(0x28));
    const auto calls = s.backlightCalls;
    clearTransfers();
    CHECK(displayBrightness(73) == Error::ok && s.backlightCalls == calls);
    CHECK(!idle.accepts({InputKind::press, 2}) && !idle.accepts({InputKind::touch_down}));
    CHECK(!idle.render(true, 60000, 5, true, false, false));
    CHECK(s.transfers.empty() && s.light == 0);

    struct Buttons {
        firmware::DisplayIdle &idle;
        std::vector<InputKind> events;
    } buttons{idle, {}};
    hardware::ButtonState power;
    const auto sample = [&](bool down, uint64_t at) {
        power.maintain(
            down, 1, 11, at,
            [](void *ctx, InputEvent event) {
                auto &b = *static_cast<Buttons *>(ctx);
                if (!b.idle.accepts(event))
                    return Error::cancelled;
                b.events.push_back(event.kind);
                return Error::ok;
            },
            &buttons);
    };
    power.edge(60000);
    sample(true, 60029);
    CHECK(!idle.render(true, 60029, 5, true, true, false));
    sample(true, 60030);
    CHECK(idle.render(false, 60030, 5, true, true, false));
    CHECK(!idle.visible() && s.light == 0);
    scene.ops[1].color = 0x07e0;
    core.paint(scene, canvas);
    displayScene(core, scene);
    idle.presented(60080);
    CHECK(s.gram == expected && s.pixelBytes == 280 * 240 * 2 && s.pixelWrites == 40);
    CHECK(s.transfers.back().bytes == std::vector<uint8_t>{0x29});
    CHECK(s.backlightAtTransfer == s.attempts && s.light == 73 && idle.visible());
    sample(true, 62000);
    power.edge(62010);
    sample(false, 62040);
    CHECK(buttons.events.empty() && !power.busy());
    power.edge(62100);
    sample(true, 62130);
    sample(true, 63130);
    power.edge(63150);
    sample(false, 63180);
    CHECK(buttons.events == (std::vector{InputKind::press, InputKind::hold, InputKind::release}));

    // A double tap wakes a static scene. A stale signal during repaint must not restart idle.
    CHECK(!idle.render(false, 63200, 5, true, false, false));
    CHECK(!idle.render(false, 68200, 5, true, false, false));
    clearTransfers();
    idle.doubleTap();
    CHECK(idle.render(false, 68201, 5, true, false, false));
    idle.doubleTap();
    displayScene(core, scene);
    idle.presented(68250);
    CHECK(s.pixelBytes == 280 * 240 * 2 && s.light == 73 && idle.visible());
    CHECK(!idle.render(false, 68300, 5, true, false, false));
    CHECK(idle.nextWake() == 71250);

    // Pairing wakes a clean scene and inhibits idle, even if the prompt lasts longer than T.
    CHECK(!idle.render(false, 73250, 5, true, false, false));
    clearTransfers();
    CHECK(idle.render(false, 73251, 5, true, false, true));
    displayScene(core, scene);
    idle.presented(73300);
    CHECK(s.pixelWrites == 40 && s.light == 73 && idle.visible());
    CHECK(!idle.render(false, 78250, 5, true, false, true));
    CHECK(idle.nextWake() == UINT64_MAX && s.light == 73);
    CHECK(!idle.render(false, 88250, 5, true, false, false));
    CHECK(idle.nextWake() == 91250);

    // A failed stop or DISPOFF restores a complete, illuminated scene immediately.
    for (bool pwm : {true, false}) {
        clearTransfers();
        s.failBacklight = pwm;
        s.failTransfer = pwm ? 0 : 1;
        const auto failedAt = idle.nextWake() + 2000;
        CHECK(idle.render(false, failedAt, 5, true, false, false));
        CHECK(!hasCommand(0x28));
        CHECK(idle.schedulingState() == flint::DisplayState::active);
        s.failTransfer = 0;
        s.failBacklight = false;
        displayScene(core, scene);
        idle.presented(failedAt + 1);
        CHECK(idle.visible() && s.light == 73 && s.pixelWrites == 40 && s.gram == expected);
        CHECK(!idle.render(false, failedAt + 1, 5, true, false, false));
    }

    // Exhaust bounded DISPON retries. Further dirty frames cannot spin or flash stale pixels.
    CHECK(!idle.render(false, 104000, 5, true, false, false));
    CHECK(!idle.accepts({InputKind::press, 1}));
    uint64_t now = 104100;
    for (unsigned delay : {100, 500, 2000, 0}) {
        CHECK(idle.render(false, now, 5, true, false, false));
        clearTransfers();
        s.failTransfer = 46;
        displayScene(core, scene);
        idle.presented(now);
        CHECK(!idle.visible() && !s.light && s.pixelWrites == 40);
        CHECK(idle.nextWake() == now + delay);
        CHECK(!idle.render(true, now + 99, 5, true, false, false));
        if (!delay)
            CHECK(idle.nextWake() == UINT64_MAX && idle.touchMode() == TouchMode::wakeOnly);
        now += delay ? delay : 100;
    }
    clearTransfers();
    s.failTransfer = 0;
    CHECK(!idle.accepts({InputKind::press, 1}));
    CHECK(idle.render(false, ++now, 5, true, false, false));
    s.failBacklight = true;
    displayScene(core, scene);
    idle.presented(now);
    CHECK(!idle.visible() && !s.light && idle.nextWake() == now + 100);
    s.failBacklight = false;
    clearTransfers();
    now += 100;
    CHECK(idle.render(false, now, 5, true, false, false));
    displayScene(core, scene);
    idle.presented(now);
    CHECK(idle.visible() && s.light == 73 && s.pixelWrites == 40);
    displayRecovery("Test recovery");
    CHECK(!idle.render(false, now + 10000, 5, true, false, false));
    CHECK(displayInRecovery() && idle.visible() && idle.nextWake() == UINT64_MAX);
    now += 11000;
    CHECK(idle.render(true, now, 5, true, false, false));
    displayScene(core, scene);
    idle.presented(now);
    CHECK(!displayInRecovery() && idle.nextWake() == now);
    CHECK(!idle.render(false, now, 5, true, false, false));
    CHECK(idle.nextWake() == now + 3000);
    // A failed brightness callback can occur with no pending scene invalidation.
    s.failBacklight = true;
    CHECK(displayBrightness(50) == Error::source_unavailable);
    s.failBacklight = false;
    CHECK(idle.render(false, now, 5, true, false, false));
    clearTransfers();
    displayScene(core, scene);
    idle.presented(now);
    CHECK(s.pixelWrites == 40 && s.light == 73 && idle.visible());
    CHECK(displayBrightness(50) == Error::ok && s.light == 50);

    // A successful recovery frame after an SPI error must not complete a static wake.
    for (const bool persistent : {false, true}) {
        now += 5000;
        CHECK(!idle.render(false, now, 5, true, false, false));
        CHECK(!idle.accepts({InputKind::press, 1}));
        for (unsigned delay : {100, 500, 2000, 0}) {
            CHECK(idle.render(false, now, 5, true, false, false));
            clearTransfers();
            s.failTransfer = 6; // First pixel write fails, then recovery succeeds.
            displayScene(core, scene);
            idle.presented(now);
            s.failTransfer = 0;
            CHECK(displayInRecovery() && displayVisible() && s.light == 50 && s.gram != expected);
            CHECK(idle.nextWake() == (delay ? now + delay : UINT64_MAX));
            CHECK(!idle.render(true, now + 99, 5, true, false, false));
            if (!delay) {
                now += 60000;
                CHECK(!idle.render(true, now, 5, true, false, false));
                CHECK(!idle.accepts({InputKind::press, 1}));
            }
            now += delay;
            if (!persistent)
                break;
        }
        CHECK(idle.render(false, now, 5, true, false, false));
        clearTransfers();
        displayScene(core, scene);
        idle.presented(now);
        CHECK(idle.visible() && !displayInRecovery() && s.gram == expected && s.pixelWrites == 40);
        CHECK(!idle.render(false, now, 5, true, false, false));
        CHECK(idle.nextWake() == now + 3000);
    }
    CHECK(s.allocations == allocations);
}

void dimmingTests(flint::Core &core) {
    using namespace flint;
    auto &s = fake();
    displayBegin();
    const auto allocations = s.allocations;
    const auto delays = s.delays.size();
    static bool reduced;
    static unsigned reads;
    const auto motion = [] {
        ++reads;
        return reduced;
    };
    // Drive only the advertised deadlines. No scene invalidations, polling or SPI.
    for (unsigned percent = 1; percent <= 100; ++percent) {
        for (const bool skip : {false, true}) {
            reduced = skip;
            reads = 0;
            CHECK(displayBrightness(percent) == Error::ok);
            firmware::DisplayIdle idle(motion);
            clearTransfers();
            CHECK(!idle.render(false, 100, 5, true, false, false));
            CHECK(s.light == percent);
            const auto initial = s.backlightCalls;
            unsigned steps = 0;
            uint64_t last = 100;
            while (idle.nextWake() < 5100) {
                const auto at = idle.nextWake();
                CHECK(at > last && at >= 3100 && at <= 3380);
                const auto before = s.light;
                CHECK(!idle.render(false, at, 5, true, false, false));
                CHECK(++steps <= 8 && s.light > 0 && s.light < before);
                CHECK(s.backlightCalls == initial + int(steps));
                CHECK(!idle.render(false, at + 1, 5, true, false, false));
                CHECK(s.backlightCalls == initial + int(steps));
                last = at;
            }
            CHECK(idle.nextWake() == 5100 && s.light == std::clamp(percent / 4, 1u, 10u));
            CHECK(reads == unsigned(percent > 1));
            CHECK(!skip || steps <= 1);
            if (percent == 100) {
                CHECK(steps == (skip ? 1u : 8u));
                std::cout << "Reduced motion " << skip << ", dim deadlines " << steps
                          << ", off at 5000 ms\n";
            }
            CHECK(!idle.render(false, 5099, 5, true, false, false));
            CHECK(s.transfers.empty() && s.light > 0);
            CHECK(!idle.render(false, 5100, 5, true, false, false));
            CHECK(s.light == 0 && idle.nextWake() == UINT64_MAX && hasCommand(0x28));
            CHECK(!idle.accepts({InputKind::press, 1}));
            CHECK(idle.render(false, 5101, 5, true, false, false));
            FlintRender::Scene scene;
            FlintRender::rect(scene, 0, 0, 280, 240, 0x0842);
            displayScene(core, scene);
            idle.presented(5102);
            CHECK(idle.visible() && s.light == percent);
        }
    }
    reduced = false;
    reads = 0;
    firmware::DisplayIdle idle(motion);
    clearTransfers();
    CHECK(!idle.render(false, 0, 15, true, false, false));
    CHECK(idle.nextWake() == 13000);
    const auto initial = s.backlightCalls;
    CHECK(!idle.render(false, 13135, 15, true, false, false));
    CHECK(s.backlightCalls == initial + 1 && idle.nextWake() == 13160 && s.light == 43);
    CHECK(displayBrightness(20) == Error::ok && s.light == 10);
    CHECK(idle.accepts({InputKind::touch_down}));
    CHECK(!idle.render(false, 13136, 15, true, false, false));
    CHECK(s.light == 20 && idle.nextWake() == 26136);
    CHECK(!idle.render(false, 26136, 15, true, false, false));
    CHECK(s.light < 20 && reads == 2);
    CHECK(!idle.render(false, 26137, 15, true, true, false));
    CHECK(s.light == 20 && idle.nextWake() == 39137);
    CHECK(!idle.render(false, 39137, 15, true, false, false));
    CHECK(s.light < 20);
    CHECK(!idle.render(false, 39138, 15, true, false, true));
    CHECK(s.light == 20 && idle.nextWake() == UINT64_MAX);
    CHECK(!idle.render(false, 40000, 15, true, false, false));
    CHECK(!idle.render(false, 53000, 15, true, false, false));
    reduced = true;
    idle.settingsChanged();
    CHECK(!idle.render(false, 53001, 15, true, false, false));
    CHECK(s.light == 5 && idle.nextWake() == 55000);
    reduced = false;
    idle.settingsChanged();
    CHECK(!idle.render(false, 53002, 15, true, false, false));
    CHECK(s.light == 5 && idle.nextWake() == 55000);
    CHECK(!idle.render(false, 53003, 30, true, false, false));
    CHECK(s.light == 20 && idle.nextWake() == 68000);
    CHECK(!idle.render(false, 68040, 30, true, false, false));
    CHECK(s.light < 20 && s.transfers.empty());
    CHECK(idle.accepts({InputKind::press, 1}));
    CHECK(!idle.render(false, 68041, 30, true, false, false));
    CHECK(s.light == 20 && idle.nextWake() == 96041);

    // A failed PWM step invalidates the cached scene. Keep the latest request
    // pending throughout retries, even after DISPON has already succeeded.
    FlintRender::Scene scene;
    FlintRender::rect(scene, 0, 0, 280, 240, 0x0842);
    s.failBacklight = true;
    CHECK(idle.render(false, 96041, 30, true, false, false));
    displayScene(core, scene);
    idle.presented(96042);
    CHECK(!idle.visible() && idle.nextWake() == 96142 && s.pixelWrites == 40);
    s.failBacklight = false;
    const auto calls = s.backlightCalls;
    CHECK(displayBrightness(61) == Error::ok && s.backlightCalls == calls);
    CHECK(!idle.render(false, 96141, 30, true, false, false));
    CHECK(idle.render(false, 96142, 30, true, false, false));
    clearTransfers();
    displayScene(core, scene);
    idle.presented(96143);
    CHECK(idle.visible() && s.light == 61 && s.pixelWrites == 40);
    // A PWM fault limited to dim levels must not keep a static clock awake
    // indefinitely by retrying the same dim step and resetting the timeout.
    CHECK(!idle.render(false, 96143, 30, true, false, false));
    CHECK(idle.nextWake() == 98041);
    CHECK(!idle.render(false, 98040, 30, true, false, false));
    CHECK(s.light == 61);
    // A failed settings callback at the off boundary must not restart the timer.
    s.failBacklight = true;
    CHECK(displayBrightness(22) == Error::source_unavailable);
    s.failBacklight = false;
    CHECK(!idle.render(false, 98041, 30, true, false, false));
    CHECK(!idle.visible() && !s.light && idle.nextWake() == UINT64_MAX);

    // A pending 2 s retry may not push the off boundary into the future.
    CHECK(!idle.accepts({InputKind::press, 1}));
    CHECK(idle.render(false, 99000, 5, true, false, false));
    displayScene(core, scene);
    idle.presented(99000);
    CHECK(idle.visible() && s.light == 61);
    CHECK(!idle.render(false, 99000, 5, true, false, false));
    s.failBacklight = true;
    for (const uint64_t at : {102000, 102100, 102600}) {
        CHECK(idle.render(false, at, 5, true, false, false));
        displayScene(core, scene);
        idle.presented(at);
        CHECK(!idle.visible());
    }
    CHECK(idle.nextWake() == 104000);
    CHECK(!idle.render(true, 103999, 5, true, false, false));
    s.failBacklight = false;
    clearTransfers();
    CHECK(!idle.render(false, 104000, 5, true, false, false));
    CHECK(hasCommand(0x28) && !s.light && idle.nextWake() == UINT64_MAX);
    CHECK(s.allocations == allocations && s.delays.size() == delays);
}

void flashlightTests(
    flint::Core &core, flint::firmware::DisplayIdle &idle, uint64_t &now, bool &rejectBrightness) {
    using namespace flint;
    auto &s = fake();
    FlintRender::Scene scene;
    const auto render = [&] {
        return idle.render(core.tick(), now, 5, true, false, false, &core);
    };
    const auto present = [&] {
        CHECK(core.scene(scene) == Error::ok);
        CHECK(!idle.waitForBrightness(core, now));
        displayScene(core, scene);
        idle.presented(now);
        CHECK(idle.visible() && displayVisible());
    };
    const auto gesture = [&](int16_t x, int16_t y, int16_t endX, int16_t endY) {
        const auto generation = core.runtime().generation();
        CHECK(idle.postInput(core, {InputKind::touch_down, 0, generation, x, y, 0, now}) ==
            Error::ok);
        CHECK(idle.postInput(core, {InputKind::touch_up, 0, generation, endX, endY, 0, now}) ==
            Error::ok);
        CHECK(render());
        present();
    };
    const auto enter = [&] {
        gesture(142, 10, 150, 90);
        gesture(210, 80, 60, 80);
        gesture(74, 120, 74, 120);
        gesture(140, 200, 140, 48);
        CHECK(s.light == 100 && scene.count == 1 && s.gram[120 * 280 + 140] == 0xffff);
    };
    const auto wake = [&] {
        CHECK(render());
        clearTransfers();
        present();
        CHECK(s.pixelBytes == 280 * 240 * 2 && s.light == 73 && scene.count > 1);
        CHECK(!render());
    };
    for (bool power : {false, true}) {
        enter();
        now += 5000;
        clearTransfers();
        CHECK(!render() && !displayVisible() && s.light == 0);
        CHECK(idle.touchMode() == TouchMode::wakeOnly && idle.nextWake() == UINT64_MAX);
        CHECK(!core.brightnessRestorePending() && !render() && s.pixelBytes == 0);
        if (power)
            CHECK(idle.postInput(core, {InputKind::press, 1, core.runtime().generation()}) ==
                Error::cancelled);
        else
            idle.doubleTap();
        wake();
    }

    // The adapter may reject a target even with PWM stopped. Core must not
    // wake repeatedly while asleep, and neither output path may reuse 100%.
    enter();
    rejectBrightness = true;
    now += 5000;
    clearTransfers();
    CHECK(!render() && core.brightnessRestorePending() && !displayVisible());
    CHECK(!render() && core.nextWake(idle.schedulingState()) == now + 1000);
    now += 1000;
    CHECK(!render() && core.brightnessRestorePending());
    CHECK(core.nextWake(idle.schedulingState()) > now + 1000 && !s.pixelBytes);
    idle.doubleTap();
    CHECK(!render() && idle.touchMode() == TouchMode::blocked);
    CHECK(idle.nextWake() == UINT64_MAX && core.nextWake(idle.schedulingState()) == now + 1000);
    now += 1000;
    CHECK(!render() && !s.pixelBytes && !s.light);
    CHECK(core.nextWake(idle.schedulingState()) == now + 1000);
    rejectBrightness = false;
    now += 1000;
    wake();

    // A failed shutdown leaves the flashlight open until the next confirmed off.
    enter();
    now += 5000;
    s.failBacklight = true;
    CHECK(render() && !idle.visible());
    s.failBacklight = false;
    present();
    CHECK(scene.count == 1 && s.light == 100);
    CHECK(!render());

    // PWR closes the light. A failed return must never light a normal frame at 100%.
    s.failBacklight = true;
    clearTransfers();
    idle.postInput(core, {InputKind::press, 1, core.runtime().generation()});
    CHECK(core.brightnessRestorePending());
    CHECK(!render() && !idle.visible() && idle.nextWake() == UINT64_MAX);
    CHECK(core.scene(scene) == Error::ok && scene.count > 1);
    displayScene(core, scene); // Even a direct synchronous frame is suppressed.
    CHECK(!s.pixelBytes && !displayVisible());
    CHECK(core.nextWake(idle.schedulingState()) == now + 1000);
    now += 999;
    CHECK(!render() && !s.pixelBytes);
    s.failBacklight = false;
    ++now;
    wake();

    Session owner{true, true, 1};
    const auto profile = [&](std::string_view name) {
        Writer request;
        request.text("power_profile");
        request.text(name);
        const auto reply = core.handle({Method::settings_set, 1, false, request.data}, owner);
        CHECK(Reader{reply.payload}.n(2) == 0);
        CHECK(render());
        present();
    };
    enter();
    profile("night");
    CHECK(scene.count == 1 && s.light == 10);
    now += 5000;
    CHECK(!render() && !displayVisible());
    idle.doubleTap();
    CHECK(render());
    present();
    CHECK(scene.count > 1 && s.light == 10);
    now += 1000;
    profile("balanced");
    CHECK(s.light == 73);

    // A role replacement can close the panel before the next ordinary tick.
    enter();
    Writer selection;
    selection.n(unsigned(Role::clock), 1);
    selection.text("system.clock/main");
    const auto reply = core.handle({Method::role_set, 1, false, selection.data}, owner);
    CHECK(Reader{reply.payload}.n(2) == 0);
    CHECK(render());
    present();
    CHECK(s.light == 73 && scene.count > 1);
}

void guardTests(flint::Core &core, flint::firmware::DisplayIdle &idle, uint64_t &now) {
    using namespace flint;
    const auto generation = core.runtime().generation();
    FlintRender::Scene scene;
    const auto shows = [&](std::string_view label) {
        CHECK(core.scene(scene) == Error::ok);
        return std::string_view(reinterpret_cast<const char *>(scene.data), scene.used)
                   .find(label) != std::string_view::npos;
    };
    const auto touch = [&](InputKind kind, int16_t x, int16_t y) {
        CHECK(idle.postInput(core, {kind, 0, generation, x, y, 0, now}) == Error::ok);
    };
    const auto gesture = [&](int16_t x, int16_t y, int16_t endX, int16_t endY) {
        touch(InputKind::touch_down, x, y);
        touch(InputKind::touch_up, endX, endY);
        CHECK(core.tick());
    };
    const auto lock = [&] {
        gesture(188, 130, 188, 130);
        CHECK(shows("Touch locked"));
        CHECK(idle.render(true, now, 5, true, false, false));
        displayScene(core, scene);
        idle.presented(now);
    };
    const auto blank = [&] {
        now += 5000;
        CHECK(!idle.render(core.tick(), now, 5, true, false, false, &core));
        CHECK(idle.touchMode() == TouchMode::wakeOnly && !displayVisible());
    };
    const auto presentLock = [&] {
        CHECK(shows("Touch locked"));
        clearTransfers();
        displayScene(core, scene);
        idle.presented(now);
        CHECK(idle.visible() && displayVisible() && fake().pixelBytes == 280 * 240 * 2);
    };

    struct Input {
        Core &core;
        firmware::DisplayIdle &idle;
        std::vector<InputKind> calls;
        Error result{};
    } input{core, idle, {}};
    hardware::ButtonState power;
    const auto sample = [&](bool down) {
        power.maintain(
            down, 1, generation, now,
            [](void *context, InputEvent event) {
                auto &input = *static_cast<Input *>(context);
                input.calls.push_back(event.kind);
                input.result = input.idle.postInput(input.core, event);
                return input.result;
            },
            &input);
    };
    const auto edge = [&](bool down) {
        power.edge(now);
        now += 30;
        sample(down);
    };
    const auto consumedPress = [&] {
        input.calls.clear();
        edge(true);
        CHECK(input.result == Error::cancelled && power.nextWake() == UINT64_MAX);
    };
    const auto finishConsumed = [&] {
        now += 1100;
        sample(true);
        edge(false);
        CHECK(input.calls == std::vector<InputKind>{InputKind::press} && !power.busy());
    };

    gesture(142, 10, 150, 90);
    gesture(210, 80, 60, 80);
    lock();
    CHECK(idle.postInput(core, {InputKind::press, 2, generation}) == Error::ok);
    CHECK(idle.postInput(core, {InputKind::release, 2, generation}) == Error::ok);
    core.tick();
    CHECK(shows("Touch locked"));
    CHECK(!idle.render(false, now, 5, true, false, false));
    blank();
    consumedPress();
    CHECK(idle.render(core.tick(), now, 5, true, power.busy(), false));
    CHECK(idle.touchMode() == TouchMode::blocked);
    presentLock();
    finishConsumed();

    // A second PWR press on the lit guard is activity even at the idle boundary.
    now += 3840; // 1100 ms held + two 30 ms debounce periods + 3840 ms = 5 s.
    consumedPress();
    CHECK(core.tick() && shows("Flashlight"));
    CHECK(idle.render(true, now, 5, true, false, false));
    CHECK(idle.nextWake() == now + 3000 && displayVisible());
    finishConsumed();

    // Without the guard, preserve the complete press, hold and release sequence.
    input.calls.clear();
    edge(true);
    CHECK(input.result == Error::ok);
    now += 1000;
    sample(true);
    edge(false);
    CHECK(input.calls == (std::vector{InputKind::press, InputKind::hold, InputKind::release}));
    lock();
    blank();
    idle.doubleTap();
    CHECK(idle.render(core.tick(), now, 5, true, false, false));
    CHECK(shows("Touch locked"));
    fake().failBacklight = true;
    displayScene(core, scene);
    idle.presented(now);
    fake().failBacklight = false;
    CHECK(!idle.visible());
    consumedPress();
    CHECK(idle.render(core.tick(), now, 5, true, power.busy(), false));
    presentLock();
    finishConsumed();

    // PWR during a hold retires the contact before the tools page takes input.
    touch(InputKind::touch_down, 140, 180);
    now += 1000;
    consumedPress();
    CHECK(core.tick() && shows("Flashlight"));
    finishConsumed();
    touch(InputKind::touch_up, 140, 180);
    core.tick();
    CHECK(shows("Flashlight"));
    lock();

    // A cancelled hold cannot unlock later. A new deliberate hold can.
    touch(InputKind::touch_down, 140, 180);
    now += 2000;
    CHECK(core.tick() && shows("Release"));
    touch(InputKind::touch_cancel, 140, 180);
    touch(InputKind::touch_up, 140, 180);
    CHECK(core.tick() && shows("Touch locked"));
    touch(InputKind::touch_down, 140, 180);
    now += 2000;
    CHECK(core.tick() && shows("Release"));
    touch(InputKind::touch_up, 140, 180);
    CHECK(core.tick() && shows("Flashlight"));
    CHECK(core.runtime().generation() == generation);
    gesture(30, 25, 30, 25);
    CHECK(!idle.render(false, now, 5, true, false, false));
}

static void ambientLightTests(
    flint::Core &core, flint::sensors::Simulation &light, uint64_t &now, flint::Session &owner) {
    using namespace flint;
    auto &s = fake();
    firmware::DisplayIdle idle([] { return false; });
    const auto render = [&](bool canWake = true, bool alert = false) {
        return idle.render(core.tick(), now, 5, canWake, false, alert, &core);
    };
    const auto present = [&] {
        FlintRender::Scene scene;
        CHECK(core.scene(scene) == Error::ok && !idle.waitForBrightness(core, now));
        clearTransfers();
        displayScene(core, scene);
        idle.presented(now);
    };
    const auto checkFrame = [&] {
        FlintRender::Scene current;
        CHECK(core.scene(current) == Error::ok);
        std::array<uint16_t, 280 * 240> expected{};
        FlintRender::Canvas canvas(expected.data(), 280, 240);
        core.paint(current, canvas);
        CHECK(s.gram == expected);
    };
    Writer time;
    time.n(1793591990, 8);
    const auto reply = core.handle({Method::time_set, 2, false, time.data}, owner);
    CHECK(Reader{reply.payload}.n(2) == unsigned(Error::ok));
    render();
    present();
    CHECK(light.nextWake() != UINT64_MAX);
    // Failed panel shutdown must leave the brightness consumer attached.
    for (bool pwm : {true, false}) {
        now += 5000;
        clearTransfers();
        s.failBacklight = pwm;
        s.failTransfer = pwm ? 0 : 1;
        const auto dirty = core.tick();
        const auto demands = light.demandCount();
        CHECK(idle.render(dirty, now, 5, true, false, false, &core));
        CHECK(idle.schedulingState() == DisplayState::active);
        s.failBacklight = false;
        s.failTransfer = 0;
        present();
        CHECK(idle.visible() && light.nextWake() != UINT64_MAX && light.demandCount() == demands);
        render();
    }
    enum class Wake { power, doubleTap, forced };
    for (auto wake : {Wake::power, Wake::doubleTap, Wake::forced}) {
        now += 5000;
        if (wake == Wake::forced) {
            // A slower independent diagnostic lease shares the same ALS.
            Writer request;
            request.n(1, 1);
            request.n(1, 2);
            request.n(sensors::bit(sensors::Channel::ambient_light), 1);
            request.n(2000);
            request.n(4000);
            const auto reply =
                core.handle({Method::sensor_diagnostic, 1, false, request.data}, owner);
            CHECK(Reader{reply.payload}.n(2) == unsigned(Error::ok));
        }
        CHECK(!render() && idle.schedulingState() == DisplayState::off && !s.light);
        if (wake == Wake::forced) {
            const auto samples = light.sampleCount();
            now += 2000;
            CHECK(
                !render() && light.sampleCount() == samples + 1 && light.nextWake() == now + 2000);
            now += 2000;
            CHECK(!render());
        }
        CHECK(light.nextWake() == UINT64_MAX);
        const auto samples = light.sampleCount();
        const auto previous = s.gram;
        // This host platform has no RTC. Only its minute checkpoint remains due.
        const auto end = now + 60000;
        const auto checkpoint = core.nextWake(idle.schedulingState());
        CHECK(checkpoint > now && checkpoint <= end);
        now = checkpoint;
        CHECK(!render() && core.nextWake(idle.schedulingState()) > end);
        now = end;
        CHECK(!render() && light.sampleCount() == samples);
        if (wake == Wake::power)
            CHECK(idle.postInput(core, {InputKind::press, 1, core.runtime().generation()}) ==
                Error::cancelled);
        if (wake == Wake::doubleTap)
            idle.doubleTap();
        CHECK(render(wake != Wake::forced));
        CHECK(light.nextWake() != UINT64_MAX && !s.light);
        if (wake == Wake::power) {
            s.failTransfer = 6;
            present();
            s.failTransfer = 0;
            CHECK(!idle.visible() && displayInRecovery());
            now += 100;
            const auto dirty = core.tick();
            const auto demands = light.demandCount();
            CHECK(idle.render(dirty, now, 5, true, false, false, &core));
            CHECK(light.demandCount() == demands);
        }
        present();
        CHECK(idle.visible() && s.pixelWrites == 40 && s.light == 73 && s.gram != previous);
        checkFrame();
        render();
    }
    // Exhaust the real wake sequence. Between attempts only deadlines can
    // drive the owner, including the final decision when the panel stays dark.
    enum class Fault { pwm, dispon, offPwm, offSpi, alert, noWake, visibleRecovery };
    const auto deadline = [&] {
        return std::min(idle.nextWake(), core.nextWake(idle.schedulingState()));
    };
    for (auto fault : {Fault::pwm, Fault::dispon, Fault::offPwm, Fault::offSpi, Fault::alert,
             Fault::noWake, Fault::visibleRecovery}) {
        for (unsigned steps = 0; idle.schedulingState() != DisplayState::off; ++steps) {
            const auto next = deadline();
            CHECK(steps < 32 && next >= now && next != UINT64_MAX);
            now = next;
            if (render()) { // Clock redraws can precede the next timeout.
                CHECK(idle.visible());
                present();
            }
        }
        CHECK(light.nextWake() == UINT64_MAX);
        const bool recovery = fault == Fault::visibleRecovery;
        const bool guard = fault == Fault::alert || fault == Fault::noWake;
        const auto attempt = [&] { return render(fault != Fault::noWake, fault == Fault::alert); };
        idle.doubleTap();
        CHECK(attempt());
        for (unsigned delay : {100, 500, 2000, 0}) {
            s.failTransfer = recovery ? 6 : fault == Fault::dispon ? 46 : 0;
            s.failBacklight = !s.failTransfer;
            present();
            s.failBacklight = false;
            s.failTransfer = 0;
            CHECK(!idle.visible() && displayVisible() == recovery);
            CHECK(light.nextWake() != UINT64_MAX);
            if (!delay)
                break;
            const auto retry = now + delay;
            CHECK(idle.nextWake() == retry);
            for (unsigned steps = 0;; ++steps) {
                const auto next = deadline();
                CHECK(steps < 16 && next >= now && next <= retry);
                now = next;
                if (attempt())
                    break;
            }
            CHECK(now == retry);
        }
        clearTransfers();
        if (recovery) {
            CHECK(idle.nextWake() == UINT64_MAX && displayInRecovery());
            CHECK(!render() && displayVisible() && s.light == 73);
        } else {
            CHECK(idle.nextWake() == now && deadline() == now);
            if (guard) {
                CHECK(!attempt() && idle.nextWake() == UINT64_MAX);
                CHECK(!hasCommand(0x28) && light.nextWake() != UINT64_MAX);
            }
            s.failBacklight = fault == Fault::offPwm;
            s.failTransfer = fault == Fault::offSpi ? 1 : 0;
            const auto calls = s.backlightCalls;
            CHECK(!render() && idle.nextWake() == UINT64_MAX);
            CHECK(s.backlightCalls == calls + 1 && s.backlightLevels.back() == 0);
            s.failBacklight = false;
            s.failTransfer = 0;
        }
        if (recovery || fault == Fault::offPwm || fault == Fault::offSpi) {
            CHECK(idle.touchMode() == TouchMode::blocked);
            const auto failedAt = now;
            const auto calls = s.backlightCalls;
            for (unsigned i = 0; i < 5; ++i) {
                const auto next = deadline();
                CHECK(next >= now && next != UINT64_MAX);
                now = next;
                CHECK(!render() && idle.nextWake() == UINT64_MAX);
                CHECK(light.nextWake() != UINT64_MAX && s.backlightCalls == calls);
            }
            CHECK(now > failedAt);
            CHECK(!idle.accepts({InputKind::press, 1}));
        } else {
            CHECK(hasCommand(0x28) && idle.touchMode() == TouchMode::wakeOnly);
            CHECK(light.nextWake() == UINT64_MAX && !s.light);
            idle.doubleTap();
        }
        CHECK(render());
        present();
        CHECK(idle.visible() && !displayInRecovery() && s.pixelWrites == 40 && s.light == 73);
        checkFrame();
        CHECK(light.nextWake() != UINT64_MAX);
        render();
    }
    // A pending conversion must not extend the wake grace period, even with
    // a finger on the display. Check the driver's actual PWM requests.
    now += 5000;
    CHECK(!render() && !s.light);
    Writer fallback;
    fallback.text("brightness_fallback");
    fallback.text("63");
    const auto updated = core.handle({Method::settings_set, 1, false, fallback.data}, owner);
    CHECK(Reader{updated.payload}.n(2) == unsigned(Error::ok));
    CHECK(light.status(1, sensors::Status::pending, Error::source_unavailable) == Error::ok);
    idle.doubleTap();
    CHECK(render());
    s.backlightLevels.clear();
    present();
    const auto touch = [&](InputKind kind) {
        CHECK(idle.postInput(core, {kind, 0, core.runtime().generation(), 140, 120, 0, now}) ==
            Error::ok);
        render();
    };
    now += 500;
    touch(InputKind::touch_down);
    now += 499;
    render();
    CHECK(s.backlightLevels == std::vector<unsigned>{73});
    ++now;
    render();
    CHECK(s.light == 68 && idle.visible());
    now += 1000;
    touch(InputKind::touch_up);
    CHECK(s.backlightLevels == (std::vector<unsigned>{73, 68, 63}));
    light.available(1, true);
    // Core applies brightness before polling the backend in the same tick.
    const auto before = light.sampleCount();
    now += 1000;
    render();
    CHECK(s.light == 63 && light.sampleCount() == before + 1);
    render();
    CHECK(s.light == 68);
    now += 1000;
    render();
    CHECK(s.light == 73);
    now += 5000;
    CHECK(!render() && !s.light);
    CHECK(light.setValue(1, sensors::Channel::ambient_light, {}) == Error::ok);
    idle.doubleTap();
    CHECK(render());
    present();
    render();
    // Keep 73% through the first frame, then follow the fresh dark-room sample.
    now += 1000;
    render();
    CHECK(s.light < 73 && s.light >= 10);
    CHECK(light.setValue(1, sensors::Channel::ambient_light, {630, 0, 0}) == Error::ok);
    now += 1000;
}

#ifdef FLINT_ENABLE_LUA
void manualClockTests(
    const std::filesystem::path &root, const char *factory, bool prior, bool timeout) {
    using namespace flint;
    auto &s = fake();
    if (!prior)
        s.failAllocationAt = s.allocations + 2;
    displayBegin();
    CHECK(prior || s.allocations == s.failAllocationAt);
    s.failAllocationAt = 0;
    uint64_t now = 1000;
    unsigned writes = 0;
    Platform platform;
    platform.system_ui = true;
    platform.monotonic = [&] { return now + s.ioTime; };
    platform.brightness_apply = displayBrightness;
    platform.rtc_read = [](uint64_t &epoch) {
        epoch = 1700000000;
        return Error::ok;
    };
    platform.rtc_set = [&](uint64_t epoch, uint64_t &token) {
        CHECK(epoch >= 1700000000 && epoch < 4102444800);
        token = ++writes;
        return Error::ok;
    };
    unsigned polls = 0;
    bool complete = false;
    platform.rtc_result = [&](uint64_t token, bool &ready) {
        CHECK(token == 1);
        ++polls;
        ready = complete;
        return Error::ok;
    };
    CHECK(std::filesystem::create_directory(root));
    Core core(root.string(), factory, platform);
    CHECK(core.begin() == Error::ok);
    core.tick();
    FlintRender::Scene scene;
    const auto frame = [&] {
        CHECK(core.scene(scene) == Error::ok);
        displayScene(core, scene);
    };
    const auto tap = [&](int16_t x, int16_t y) {
        for (auto kind : {InputKind::touch_down, InputKind::touch_up}) {
            now += 33;
            CHECK(core.postInput({kind, 0, core.runtime().generation(), x, y, 0,
                      platform.monotonic()}) == Error::ok);
            core.tick();
        }
    };
    const auto confirm = [&] {
        CHECK(core.launch("system.settings", "main") == Error::ok);
        core.tick();
        frame();
        tap(120, 75);
        frame();
        tap(140, 187);
        frame();
        tap(225, 140);
        frame();
        tap(195, 200);
        CHECK(core.frameAcknowledgementPending());
        CHECK(core.scene(scene) == Error::ok);
    };
    for (int failure : {1, 45, 46, 0}) {
        confirm();
        CHECK(displayOff());
        clearTransfers();
        s.failTransfer = failure;
        s.failBacklight = !failure;
        displayScene(core, scene);
        s.failTransfer = 0;
        s.failBacklight = false;
        CHECK(!core.frameAcknowledgementPending());
        CHECK(failure == 1 || failure == 45 ? displayInRecovery() : !displayVisible());
        tap(120, 140);
        CHECK(writes == 0);
    }

    confirm();
    const auto stale = scene;
    frame();
    tap(195, 200);
    frame();
    tap(195, 200);
    CHECK(core.frameAcknowledgementPending());
    displayScene(core, stale);
    CHECK(core.frameAcknowledgementPending());
    clearTransfers();
    frame();
    CHECK(!core.frameAcknowledgementPending() && s.pixelWrites == 40);
    const auto shown = platform.monotonic();
    hardware::TouchRecords records;
    input::TouchState state;
    const auto generation = core.runtime().generation();
    const auto push = [&](uint64_t at, bool down) {
        records.push({at, generation, 120, 140, true, down});
    };
    const auto drain = [&] {
        std::array<hardware::RawTouch, 16> batch{};
        bool lost{};
        const auto count = records.drain(batch, lost);
        const auto post = [](void *context, InputEvent event) {
            return static_cast<Core *>(context)->postInput(event);
        };
        if (lost)
            state.sample(false, false, 0, 0, generation, platform.monotonic(), post, &core);
        for (size_t i = 0; i < count; ++i) {
            const auto &r = batch[i];
            state.sample(r.valid, r.down, r.x, r.y, generation, r.at, post, &core);
        }
        core.tick();
    };
    // The initial contact can precede the final PWM call or share its timestamp.
    // A later stationary report must not replace that first timestamp.
    const auto down = prior ? shown - 1 : shown;
    push(down, true);
    push(shown + 1, true);
    push(shown + 2001, false);
    now += 2100;
    drain();
    CHECK(writes == 0);

    push(shown + 2101, true);
    ++now;
    drain();
    for (unsigned i = 0; i < 17; ++i)
        records.push({shown + 2102 + i, generation, 0, 0, false, false});
    push(shown + 2200, false);
    now += 100;
    drain();
    CHECK(records.overflows() == 1 && writes == 0);

    push(shown + 2202, true);
    ++now;
    drain();
    CHECK(writes == 0);
    push(shown + 4202, false);
    push(shown + 4203, false);
    now += 2001;
    drain();
    CHECK(writes == 1);
    const auto contains = [&](std::string_view text) {
        CHECK(core.scene(scene) == Error::ok);
        return std::string_view(reinterpret_cast<const char *>(scene.data), scene.used)
                   .find(text) != std::string_view::npos;
    };
    CHECK(contains("Writing to RTC"));
    now += 50;
    core.tick();
    CHECK(polls > 0 && contains("Writing to RTC"));
    const auto pendingPolls = polls;
    complete = true;
    now += timeout ? 4950 : 50;
    core.tick();
    CHECK(writes == 1 && !contains("Writing to RTC"));
    CHECK(contains("Time set") == timeout);
    CHECK(contains("RTC unconfirmed") == timeout);
    CHECK(timeout ? polls == pendingPolls : polls > pendingPolls);
}

void removalTests(const std::filesystem::path &root, const char *factory, bool prior) {
    using namespace flint;
    namespace fs = std::filesystem;
    auto &s = fake();
    if (!prior)
        s.failAllocationAt = s.allocations + 2;
    displayBegin();
    CHECK(prior || s.allocations == s.failAllocationAt);
    s.failAllocationAt = 0;
    Platform platform;
    Platform::PairingPrompt prompt;
    platform.system_ui = true;
    platform.pairing_prompt = [&] { return prompt; };
    uint64_t now = 1000;
    // Advance one millisecond per SPI/PWM call to distinguish paint from completion.
    platform.monotonic = [&] { return now + s.ioTime; };
    platform.brightness_apply = displayBrightness;
    CHECK(fs::create_directory(root));
    Core core(root.string(), factory, platform);
    CHECK(core.begin() == Error::ok);
    const auto sample = fs::path(factory).parent_path() / "examples/counter/sample.ignit";
    fs::copy_file(sample, core.packages().staging());
    std::string id;
    CHECK(core.packages().commit(core.packages().staging(), id) == Error::ok);
    const auto ref = root / (id + ".ref");
    int slot = 0;
    core.packages().visit([&](const Installed &app) {
        if (app.manifest.id == id)
            return false;
        for (const auto &item : app.manifest.components)
            if (launcherApp(app, item))
                ++slot;
        return true;
    });
    const auto touch = [&](InputKind kind, int16_t y, uint64_t at = 0) {
        now += 33;
        CHECK(core.postInput({kind, 0, core.runtime().generation(), 120, y, 0,
                  at ? at : platform.monotonic()}) == Error::ok);
        core.tick();
    };
    const auto tap = [&](int16_t y, uint64_t at = 0) {
        touch(InputKind::touch_down, y, at);
        touch(InputKind::touch_up, y);
    };
    FlintRender::Scene scene;
    const auto read = [&] {
        CHECK(core.scene(scene) == Error::ok);
        return std::string(reinterpret_cast<const char *>(scene.data), scene.used);
    };
    const auto confirmation = [&] {
        CHECK(core.launch("system.launcher", "main") == Error::ok);
        core.tick();
        CHECK(core.postInput({InputKind::rotate, -32, core.runtime().generation()}) == Error::ok);
        core.tick();
        CHECK(core.postInput({InputKind::rotate, slot, core.runtime().generation()}) == Error::ok);
        core.tick();
        read();
        int16_t y = -1;
        for (unsigned i = 0; i < scene.count; ++i) {
            const auto &op = scene.ops[i];
            if (op.kind == FlintRender::CatalogIcon && op.extra == unsigned(slot + 1))
                y = op.y + 24;
        }
        CHECK(y > 0);
        displayScene(core, scene);
        touch(InputKind::touch_down, y);
        now += 567;
        touch(InputKind::touch_up, y);
        CHECK(read().find("Publisher") != std::string::npos);
        displayScene(core, scene);
        tap(202);
        CHECK(read().find("Remove package?") != std::string::npos);
        CHECK(core.frameAcknowledgementPending());
    };

    confirmation();
    const auto stale = scene;
    // Force full GRAM writes, then fail CASET, the final stripe, DISPON or PWM.
    for (int failure : {1, 45, 46, 0}) {
        CHECK(displayOff());
        clearTransfers();
        s.failTransfer = failure;
        s.failBacklight = !failure;
        displayScene(core, scene);
        s.failTransfer = 0;
        s.failBacklight = false;
        if (failure == 1 || failure == 45)
            CHECK(displayInRecovery() && displayVisible());
        else
            CHECK(!displayVisible() && s.pixelWrites == 40);
        CHECK(read().find("Remove package?") == std::string::npos);
        CHECK(fs::exists(ref));
        confirmation();
    }
    scene.valid = false;
    displayScene(core, scene);
    CHECK(displayInRecovery() && read().find("Remove package?") == std::string::npos);
    confirmation();

    // The old page has identical text, but belongs to a cancelled interaction.
    displayScene(core, stale);
    core.notifyFramePresented(stale);
    tap(150);
    CHECK(core.frameAcknowledgementPending() && fs::exists(ref));
    clearTransfers();
    displayScene(core, scene);
    CHECK(!core.frameAcknowledgementPending() && s.pixelBytes == 280 * 240 * 2);
    const auto completed = platform.monotonic();
    tap(150, completed - 1);
    tap(150, completed);
    CHECK(fs::exists(ref));

    // Losing the pressed-state repaint must cancel even a previously visible prompt.
    touch(InputKind::touch_down, 150);
    read();
    clearTransfers();
    s.failTransfer = 1;
    displayScene(core, scene);
    s.failTransfer = 0;
    CHECK(displayInRecovery());
    touch(InputKind::touch_up, 150);
    CHECK(fs::exists(ref));

    // A PWM fault between frames invalidates the prompt before a repaint.
    confirmation();
    displayScene(core, scene);
    firmware::DisplayIdle idle([] { return true; });
    CHECK(!idle.render(false, platform.monotonic(), 5, true, false, false, &core));
    now += 3000;
    s.failBacklight = true;
    CHECK(idle.render(false, platform.monotonic(), 5, true, false, false, &core));
    s.failBacklight = false;
    CHECK(!displayVisible() && read().find("Remove package?") == std::string::npos);
    displayScene(core, scene);
    CHECK(displayVisible() && fs::exists(ref));

    // Pressing PWR on a visible question closes it. The button's release
    // must not activate the underlying row, even after the menu repaints.
    confirmation();
    displayScene(core, scene);
    CHECK(displayVisible() && !core.frameAcknowledgementPending());
    {
        const auto owner = core.runtime().generation();
        struct PowerInput {
            Core &core;
            firmware::DisplayIdle idle{[] { return true; }};
            unsigned events = 0;
        } input{core};
        hardware::ButtonState power;
        const auto edge = [&](bool down) {
            power.edge(platform.monotonic());
            now += 30;
            power.maintain(
                down, 1, core.runtime().generation(), platform.monotonic(),
                [](void *context, InputEvent event) {
                    auto &input = *static_cast<PowerInput *>(context);
                    ++input.events;
                    return input.idle.postInput(input.core, event);
                },
                &input);
            core.tick();
        };
        edge(true);
        CHECK(read().find("Remove package?") == std::string::npos);
        displayScene(core, scene);
        now += 60;
        edge(false);
        CHECK(core.runtime().generation() == owner);
        CHECK(input.events == 1 && !power.busy() && fs::exists(ref));
    }

    // The owner processes the setting and touch release before Core::tick.
    // A failed PWM write in that tick must cancel removal before idle.render().
    confirmation();
    displayScene(core, scene);
    CHECK(displayVisible() && !core.frameAcknowledgementPending());
    touch(InputKind::touch_down, 150);
    read();
    displayScene(core, scene);
    Session session{true, true, 1};
    Writer level;
    level.text("brightness_manual");
    level.text("63");
    const auto reply = core.handle({Method::settings_set, 1, false, level.data}, session);
    CHECK(Reader{reply.payload}.n(2) == 0);
    const auto calls = s.backlightCalls;
    s.failBacklight = true;
    touch(InputKind::touch_up, 150);
    s.failBacklight = false;
    CHECK(s.backlightCalls == calls + 1 && s.backlightLevels.back() == 63 && !displayVisible());
    CHECK(fs::exists(ref));
    CHECK(
        !core.frameAcknowledgementPending() && read().find("Remove package?") == std::string::npos);
    firmware::DisplayIdle restore([] { return true; });
    CHECK(restore.render(true, platform.monotonic(), 5, true, false, false, &core));
    displayScene(core, scene);
    restore.presented(platform.monotonic());
    CHECK(restore.visible() && displayVisible());
    now += 1000;
    core.tick();
    CHECK(s.light == 63 && fs::exists(ref));

    confirmation();
    displayScene(core, scene);
    touch(InputKind::touch_down, 150);
    prompt.code = 123456;
    touch(InputKind::touch_up, 150);
    CHECK(read().find("123456") != std::string::npos);
    displayScene(core, scene);
    prompt.code = -1;
    core.tick();
    CHECK(fs::exists(ref));

    confirmation();
    CHECK(displayOff());
    displayScene(core, scene);
    CHECK(displayVisible());
    tap(150, platform.monotonic() - 1); // Before the final PWM call.
    CHECK(fs::exists(ref));
    clearTransfers();
    displayScene(core, scene);
    CHECK(!s.attempts);
    tap(150);
    CHECK(!fs::exists(ref));
    touch(InputKind::touch_up, 150);
    CHECK(read().find("Package removed") != std::string::npos);
    displayScene(core, scene);
    tap(202);
    core.tick();

    // The panel is on, but Recovery must never expose the hidden launcher.
    firmware::DisplayIdle guard([] { return true; });
    const auto generation = core.runtime().generation();
    const auto post = [&](InputKind kind, int key = 0) {
        return guard.postInput(core, {kind, key, generation, 100, 40, 0, platform.monotonic()});
    };
    const auto render = [&] {
        return guard.render(core.tick(), platform.monotonic(), 5, true, false, false, &core);
    };
    const auto present = [&](bool fail) {
        read();
        clearTransfers();
        s.failTransfer = fail ? 1 : 0;
        displayScene(core, scene);
        s.failTransfer = 0;
        guard.presented(platform.monotonic());
    };
    const auto retry = [&] {
        const auto press = post(InputKind::press, 1);
        const auto release = post(InputKind::release, 1);
        const bool repaint = render();
        CHECK(core.runtime().generation() == generation);
        CHECK(press == Error::cancelled && release == Error::cancelled && repaint);
    };
    const auto blocked = [&] {
        CHECK(displayVisible() && displayInRecovery() && guard.touchMode() == TouchMode::blocked);
        CHECK(post(InputKind::touch_down) == Error::cancelled);
        CHECK(post(InputKind::touch_up) == Error::cancelled);
        CHECK(post(InputKind::press, 2) == Error::cancelled);
        CHECK(post(InputKind::hold, 2) == Error::cancelled);
        CHECK(post(InputKind::release, 2) == Error::cancelled);
        CHECK(!render() && guard.nextWake() == UINT64_MAX);
        CHECK(core.nextWake() > platform.monotonic());
    };
    render();
    present(false);
    CHECK(post(InputKind::press, 2) == Error::ok);
    CHECK(render());
    present(true);
    CHECK(displayInRecovery() && displayVisible());
    retry();
    present(true);
    blocked();
    retry();
    present(false);
    CHECK(guard.touchMode() == TouchMode::active && s.pixelBytes == 280 * 240 * 2);
    CHECK(!render() && core.runtime().generation() == generation);
    CHECK(guard.nextWake() == platform.monotonic() + 3000);
    now += 3000;
    CHECK(!render() && s.light == 10);
    CHECK(post(InputKind::touch_down) == Error::ok);
    CHECK(render() && s.light == 63);
    CHECK(post(InputKind::touch_cancel) == Error::ok);
    render();
    present(false);

    // No framebuffer at boot. Once Recovery is visible and the launcher
    // has settled, another failed frame must not schedule an immediate retry.
    s.failAllocation = true;
    displayBegin();
    s.failAllocation = false;
    read();
    displayScene(core, scene);
    CHECK(displayVisible() && displayInRecovery());
    core.tick();
    read();
    displayScene(core, scene);
    CHECK(core.nextWake() > platform.monotonic());
    CHECK(!core.tick());
    guard.presented(platform.monotonic());
    blocked();
    retry();
    present(false);
    blocked();
}
#endif

void settingsTests(const char *temp, const char *factory) {
    using namespace flint;
    namespace fs = std::filesystem;
    const auto path = fs::path(temp) /
        ("display-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    CHECK(fs::create_directories(path));
    {
        uint64_t now = 0;
        sensors::Simulation light;
        sensors::Source source;
        source.id = 1;
        source.channels = sensors::bit(sensors::Channel::ambient_light);
        CHECK(light.add(source) == Error::ok);
        CHECK(light.setValue(1, sensors::Channel::ambient_light, {630, 0, 0}) == Error::ok);
        Platform platform;
        platform.sensors = &light;
        platform.monotonic = [&] { return now; };
        bool rejectBrightness = false;
        platform.brightness_apply = [&](unsigned value) {
            return rejectBrightness ? Error::io_error : displayBrightness(value);
        };
        platform.system_ui = true;
        platform.require_factory = true;
        platform.read_only_factory = true;
        platform.rename_open_files = false;
        platform.background = board::Background;
        platform.microseconds = [&] { return now * 1000; };
        platform.mute_apply = [](bool) { return Error::ok; };
        platform.beep = [](unsigned, unsigned) {
            CHECK(false); // A muted alarm still needs its visible system prompt.
            return Error::ok;
        };
        displayBegin();
        Core core(path.string(), factory, platform);
        CHECK(core.begin() == Error::ok);
        Session owner{true, true, 1};
        const auto set = [&](std::string_view key, std::string_view value) {
            Writer payload;
            payload.text(key);
            payload.text(value);
            const auto reply = core.handle({Method::settings_set, 1, false, payload.data}, owner);
            CHECK(Reader{reply.payload}.n(2) == unsigned(Error::ok));
        };
        CHECK(!core.reducedMotion());
        set("reduce_motion", "1");
        CHECK(core.reducedMotion());
        set("reduce_motion", "0");
        CHECK(!core.reducedMotion());

        // Revert an unacknowledged setting before Core retries. Core already
        // considers 73% applied, so there is no subsequent callback to fix it.
        auto &s = fake();
        set("brightness_manual", "73");
        now = 1000;
        core.tick();
        CHECK(s.light == 73);
        firmware::DisplayIdle idle([] { return false; });
        CHECK(!idle.render(false, now, 5, true, false, false));
        set("brightness_manual", "42");
        s.failBacklight = true;
        now = 2000;
        core.tick();
        CHECK(!displayVisible() && idle.render(false, now, 5, true, false, false));
        s.failBacklight = false;
        set("brightness_manual", "73");
        FlintRender::Scene scene;
        CHECK(core.scene(scene) == Error::ok);
        displayScene(core, scene);
        idle.presented(now);
        CHECK(s.light == 73 && idle.visible());
        now = 3000;
        core.tick();
        CHECK(s.light == 73);

        flashlightTests(core, idle, now, rejectBrightness);
#ifdef FLINT_ENABLE_LUA
        guardTests(core, idle, now);
        // Drive the real editor, scheduler and display with a muted one-shot alarm.
        set("brightness_mode", "automatic");
        set("audio_muted", "1");
        set("show_seconds", "1");
        set("utc_offset", "180");
        Writer time;
        time.n(1793591990, 8); // 06:59:50 local, ten seconds before the editor default.
        const auto reply = core.handle({Method::time_set, 2, false, time.data}, owner);
        CHECK(Reader{reply.payload}.n(2) == unsigned(Error::ok));
        CHECK(core.launch("system.alarms", "main") == Error::ok);
        core.tick();
        const auto tap = [&](int16_t x, int16_t y) {
            for (auto kind : {InputKind::touch_down, InputKind::touch_up}) {
                CHECK(core.postInput({kind, 0, core.runtime().generation(), x, y, 0, now}) ==
                    Error::ok);
                core.tick();
                CHECK(core.lastLogicError() == Error::ok);
            }
        };
        tap(80, 80);
        tap(195, 203);
        CHECK(core.launch("system.clock", "main") == Error::ok);
        core.tick();
        const auto generation = core.runtime().generation();
        CHECK(!core.alarmRinging());
        CHECK(!idle.render(false, now, 5, true, false, false, &core));
        now += 5000;
        core.tick();
        CHECK(!idle.render(false, now, 5, true, false, false, &core));
        CHECK(!idle.visible() && !s.light && idle.schedulingState() == DisplayState::off);
        CHECK(light.nextWake() == UINT64_MAX);
        CHECK(core.nextWake() == now + 1000);
        CHECK(core.nextWake(idle.schedulingState()) == now + 5000);
        now += 5000;
        const bool dirty = core.tick();
        CHECK(core.alarmRinging());
        CHECK(idle.render(dirty, now, 5, true, false, core.alarmRinging(), &core));
        CHECK(light.nextWake() != UINT64_MAX);
        CHECK(!idle.visible() && idle.schedulingState() == DisplayState::active);
        CHECK(core.scene(scene) == Error::ok);
        clearTransfers();
        displayScene(core, scene);
        idle.presented(now);
        CHECK(idle.visible() && s.light == 73 && s.pixelWrites == 40);
        set("brightness_mode", "manual");
        now += 6000;
        core.tick();
        CHECK(core.alarmRinging());
        CHECK(!idle.render(false, now, 5, true, false, core.alarmRinging()));
        CHECK(idle.nextWake() == UINT64_MAX && s.light == 73);
        tap(205, 195);
        CHECK(!core.alarmRinging() && core.runtime().generation() == generation);
        CHECK(!idle.render(false, now, 5, true, false, core.alarmRinging()));
        CHECK(idle.nextWake() == now + 3000);

        // Start a minute, leave Countdown and let the panel go dark. The scheduler must
        // wake the panel at the monotonic deadline even when the buzzer is muted.
        CHECK(core.launch("system.timer", "main") == Error::ok);
        core.tick();
        tap(40, 140);
        const auto deadline = now + 60000;
        CHECK(core.launch("system.clock", "main") == Error::ok);
        core.tick();
        const auto clockGeneration = core.runtime().generation();
        now += 5000;
        core.tick();
        CHECK(!idle.render(false, now, 5, true, false, core.alarmRinging(), &core));
        CHECK(!idle.visible() && !s.light);
        now = deadline - 1;
        core.tick();
        CHECK(!core.alarmRinging() && core.nextWake(idle.schedulingState()) == deadline);
        CHECK(!idle.render(false, now, 5, true, false, false));
        now = deadline;
        const bool countdownDirty = core.tick();
        CHECK(core.alarmRinging());
        CHECK(idle.render(countdownDirty, now, 5, true, false, core.alarmRinging(), &core));
        CHECK(core.scene(scene) == Error::ok);
        clearTransfers();
        displayScene(core, scene);
        idle.presented(now);
        CHECK(idle.visible() && s.light == 73 && s.pixelWrites == 40);
        tap(205, 195);
        CHECK(!core.alarmRinging() && core.runtime().generation() == clockGeneration);
        CHECK(!idle.render(false, now, 5, true, false, false));
        CHECK(idle.nextWake() == now + 3000);

        // Discover the actual row. Directory order differs between host and LittleFS.
        int32_t packages = 0, rows = 0, events = -1;
        core.packages().visit([&](const Installed &installed) {
            CHECK(installed.factory);
            ++packages;
            for (const auto &component : installed.manifest.components) {
                if (!launcherApp(installed, component))
                    continue;
                if (installed.manifest.id == "system.calendar") {
                    CHECK(events == -1 && component.id == "main");
                    events = rows;
                }
                ++rows;
            }
            return true;
        });
        CHECK(packages == 14 && rows == 6 && events >= 0);
        set("reduce_motion", "1");
        CHECK(core.launch("system.launcher", "main") == Error::ok);
        core.tick();
        CHECK(
            core.postInput({InputKind::rotate, events, core.runtime().generation()}) == Error::ok);
        core.tick();
        CHECK(core.scene(scene) == Error::ok);
        int16_t eventY = -1;
        for (unsigned i = 0; i < scene.count; ++i) {
            const auto &op = scene.ops[i];
            if (op.kind == FlintRender::CatalogIcon && op.extra == unsigned(events + 1))
                eventY = op.y + 24;
        }
        CHECK(eventY > 0);
        tap(130, eventY);
        CHECK(core.runtime().manifest().id == "system.calendar");

        // Save a local event on Monday 2 November 2026 at 09:00 (UTC+3).
        tap(23, 108);
        tap(140, 203);
        tap(140, 65);
        tap(44, 69);
        tap(205, 210);
        tap(180, 203);
        CHECK(core.runtime().component().id == "day");
        CHECK(fs::is_regular_file(path / "app-system.calendar.kv"));
        CHECK(core.scene(scene) == Error::ok);
        const std::string_view agenda(reinterpret_cast<const char *>(scene.data), scene.used);
        CHECK(agenda.find("02.11.2026") != std::string_view::npos);
        CHECK(agenda.find("09:00   A") != std::string_view::npos);
        clearTransfers();
        displayScene(core, scene);
        idle.presented(now);
        CHECK(s.pixelWrites > 0 && s.light == 73);

        // Calendar entries have no alert and must leave a dark panel asleep.
        now += 5000;
        core.tick();
        CHECK(!idle.render(false, now, 5, true, false, core.alarmRinging(), &core));
        CHECK(!idle.visible() && !s.light);
        clearTransfers();
        constexpr uint64_t eventEpoch = 1793599200;
        CHECK(core.now() < eventEpoch);
        now += (eventEpoch - core.now()) * 1000;
        const bool eventDirty = core.tick();
        CHECK(core.now() == eventEpoch && !core.alarmRinging());
        CHECK(!idle.render(eventDirty, now, 5, true, false, core.alarmRinging()));
        CHECK(!idle.visible() && !s.light && s.pixelWrites == 0);

        // Reopening Apps must keep the last four factory entries, even when the
        // launcher is prepared while the clock owns a sleeping Spark display.
        CHECK(core.launch("system.launcher", "main") == Error::ok);
        core.tick();
        CHECK(core.postInput({InputKind::rotate, rows, core.runtime().generation()}) == Error::ok);
        core.tick();
        const auto checkLastPage = [&] {
            CHECK(core.scene(scene) == Error::ok);
            int32_t row = rows - 4;
            for (unsigned i = 0; i < scene.count; ++i) {
                const auto &op = scene.ops[i];
                if (op.kind == FlintRender::CatalogIcon) {
                    ++row;
                    CHECK(op.extra == unsigned(row));
                }
            }
            CHECK(row == rows);
        };
        checkLastPage();
        set("reduce_motion", "0");
        CHECK(core.launch("system.clock", "main") == Error::ok);
        core.tick();
        CHECK(core.scene(scene) == Error::ok);
        CHECK(core.prewarmLauncherPreview());
        CHECK(core.launch("system.launcher", "main") == Error::ok);
        core.tick();
        checkLastPage();
        CHECK(!idle.visible() && !s.light && s.pixelWrites == 0);

        // Wake the stock face within the same minute, while its seconds binding is cached.
        CHECK(core.launch("system.clock", "main") == Error::ok);
        core.tick();
        CHECK(core.scene(scene) == Error::ok);
        const auto clockText = [&] {
            return std::string_view(reinterpret_cast<const char *>(scene.data), scene.used);
        };
        CHECK(clockText().find("09:00:00") != std::string_view::npos);
        CHECK(core.nextWake(idle.schedulingState()) > now + 7000);
        now += 7000;
        CHECK(!idle.accepts({InputKind::press, 1}));
        CHECK(idle.render(core.tick(), now, 5, true, false, false, &core));
        CHECK(core.scene(scene) == Error::ok &&
            clockText().find("09:00:07") != std::string_view::npos);
        clearTransfers();
        displayScene(core, scene);
        idle.presented(now);
        CHECK(idle.visible() && s.light == 73 && s.pixelBytes == 280 * 240 * 2);
#endif
        set("power_profile", "night");
        set("brightness_manual", "10");
    }

    {
        uint64_t now = 0;
        sensors::Simulation light;
        sensors::Source source;
        source.id = 1;
        source.channels = sensors::bit(sensors::Channel::ambient_light);
        CHECK(light.add(source) == Error::ok);
        CHECK(light.setValue(1, sensors::Channel::ambient_light, {630, 0, 0}) == Error::ok);
        Platform platform;
        platform.sensors = &light;
        platform.monotonic = [&] { return now; };
        platform.brightness_apply = displayBrightness;
        platform.system_ui = true;
        platform.read_only_factory = true;
        displayBegin();
        Core core((path / "ambient").string(), factory, platform);
        CHECK(core.begin() == Error::ok);
        Session owner{true, true, 1};
        for (auto [key, value] : {std::pair{"brightness_manual", "73"},
                 std::pair{"brightness_fallback", "73"}, std::pair{"brightness_mode", "automatic"}}) {
            Writer payload;
            payload.text(key);
            payload.text(value);
            const auto result = core.handle({Method::settings_set, 1, false, payload.data}, owner);
            CHECK(Reader{result.payload}.n(2) == unsigned(Error::ok));
            now += 1000;
            core.tick();
        }
        ambientLightTests(core, light, now, owner);
        Writer manual;
        manual.text("brightness_mode");
        manual.text("manual");
        const auto result = core.handle({Method::settings_set, 1, false, manual.data}, owner);
        CHECK(Reader{result.payload}.n(2) == unsigned(Error::ok));
        core.tick();
        CHECK(light.nextWake() == UINT64_MAX);
    }

    // appSetup prepares the panel before Core loads the durable settings.
    for (bool powerOn : {true, false}) {
        auto &s = fake();
        s.light = 0; // Hardware initialization starts PWM at duty zero.
        s.backlightLevels.clear();
        uint64_t now = 0;
        Platform platform;
        platform.monotonic = [&] { return now; };
        platform.power_on = powerOn;
        platform.brightness_apply = displayBrightness;
        displayBegin();
        Core core(path.string(), factory, platform);
        CHECK(core.begin() == Error::ok);
        FlintRender::Scene scene;
        CHECK(core.scene(scene) == Error::ok);
        displayScene(core, scene);
        // The first boot uses the saved manual level; the restart uses the night cap.
        CHECK(s.backlightLevels == (std::vector<unsigned>{10}));
        CHECK(displayOff());
        clearTransfers();
        displayScene(core, scene);
        CHECK(s.backlightLevels == (std::vector<unsigned>{10, 0, 10}));
        CHECK(s.pixelWrites == 40 && s.backlightAtTransfer == s.attempts);
        if (powerOn) {
            Session owner{true, true, 1};
            Writer payload;
            payload.text("brightness_manual");
            payload.text("90");
            const auto reply = core.handle({Method::settings_set, 1, false, payload.data}, owner);
            CHECK(Reader{reply.payload}.n(2) == unsigned(Error::ok));
        }
    }
#ifdef FLINT_ENABLE_LUA
    manualClockTests(path / "clock-prior", factory, true, false);
    manualClockTests(path / "clock-single", factory, false, true);
    removalTests(path / "prior", factory, true);
    removalTests(path / "single", factory, false);
#endif
    fs::remove_all(path);
}

void displayTests() {
    auto &s = fake();
    CHECK(FLINT_HAS_BACKLIGHT && FLINT_BACKLIGHT_OUTPUT == 15);
    s.failBus = true;
    displayBegin();
    CHECK(s.backlightCalls == 0);
    s.failBus = false;
    clearTransfers();
    displayBegin();
    CHECK(s.pixelBytes == 280 * 240 * 2);
    CHECK(s.pixelWrites == 40);
    CHECK(s.transfers.back().bytes == std::vector<uint8_t>{0x29});
    CHECK(s.backlightCalls == 0 && !displayVisible());
    CHECK(displayBrightness(100) == flint::Error::ok);
    CHECK(s.backlightCalls == 1 && s.backlightAtTransfer == s.attempts);
    CHECK(std::all_of(s.gram.begin(), s.gram.end(), [](auto c) { return c == 0x1082; }));
    flint::Core core("", "", {});
    FlintRender::Scene scene;
    FlintRender::rect(scene, 0, 0, 280, 240, 0x0842);
    FlintRender::rect(scene, 17, 35, 11, 9, 0xf800);
    FlintRender::text(scene, 12, 90, "FlinT", 0xffff);
    std::array<uint16_t, 280 * 240> expected{};
    FlintRender::Canvas canvas(expected.data(), 280, 240);
    core.paint(scene, canvas);
    // A failed brightness request is reported but does not disable rendering.
    flint::Values diagnostics;
    displayDiagnostics(diagnostics);
    const auto errors = std::stoul(diagnostics.at("display_errors"));
    s.failBacklight = true;
    displayBegin();
    CHECK(displayBrightness(10) == flint::Error::source_unavailable);
    s.failBacklight = false;
    displayDiagnostics(diagnostics);
    CHECK(std::stoul(diagnostics.at("display_errors")) == errors + 1);
    clearTransfers();
    const auto allocations = s.allocations;
    displayScene(core, scene);
    CHECK(s.gram == expected && s.light == 10);
    CHECK(s.allocations == allocations);
    CHECK(s.pixelBytes == 280 * 240 * 2);
    CHECK(s.transfers.size() == 5 + 40); // Six-row synchronous stripes.
    clearTransfers();
    displayScene(core, scene);
    CHECK(s.transfers.empty());
    scene.ops[1].x = 19;
    const auto old = s.gram;
    FlintRender::Canvas changed(expected.data(), 280, 240);
    core.paint(scene, changed);
    clearTransfers();
    displayScene(core, scene);
    CHECK(s.gram == expected && s.gram != old);
    CHECK(s.pixelBytes == 13 * 9 * 2); // union of old and new odd-width rectangles
    CHECK(s.pixelWrites == 1 && s.transfers.size() == 6);
    CHECK(commandData(0x2a).bytes == (std::vector<uint8_t>{0, 37, 0, 49}));
    clearTransfers();
    displayRecovery("Test error");
    CHECK(s.allocations == allocations);
    CHECK(s.pixelBytes == 280 * 240 * 2);
    CHECK(s.pixelWrites == 40);
    expected.fill(0x1082);
    FlintRender::Canvas recovery(expected.data(), 280, 240);
    const int ascent = FlintRender::be32(FlintRender::fontData(FlintRender::Body) + 16);
    for (const auto &[text, top] : {std::pair{"Recovery", 24}, std::pair{"Test error", 74},
             std::pair{"Connect USB", 180}, std::pair{"Open Flare to recover", 207}})
        recovery.label(20, top + ascent, reinterpret_cast<const uint8_t *>(text),
            std::char_traits<char>::length(text), top == 24 || top == 180 ? 0x8f3d : 0xf7bf,
            FlintRender::Body, false);
    CHECK(s.gram == expected);
    const std::string longReason(2000, 'W');
    displayRecovery(longReason.c_str());
    CHECK(std::equal(s.gram.begin() + 174 * 280, s.gram.end(), expected.begin() + 174 * 280));
    displayRecovery("Test error");
    clearTransfers();
    displayScene(core, scene);
    CHECK(s.pixelBytes == 280 * 240 * 2); // recovery forces full repaint
    CHECK(s.gram != expected);
    clearTransfers();
    scene.ops[1].color = 0x07e0;
    s.failTransfer = 6; // first pixel transfer, after CASET/RASET/RAMWR
    displayScene(core, scene);
    CHECK(s.pixelBytes == 280 * 240 * 2); // independent recovery after failed transfer
    s.failTransfer = 0;
    clearTransfers();
    displayScene(core, scene);
    CHECK(s.pixelBytes == 280 * 240 * 2); // failed frame was never cached
    clearTransfers();
    auto invalid = scene;
    invalid.width = 320;
    displayScene(core, invalid);
    CHECK(s.pixelBytes == 280 * 240 * 2);
    s.noPsram = true;
    displayBegin();
    CHECK(s.allocations == allocations + 2); // preferred PSRAM, then internal fallback
    s.failAllocation = true;
    displayBegin();
    CHECK(!displayVisible());
    CHECK(displayBrightness(10) == flint::Error::ok && s.light == 10 && displayVisible());
    const auto recoveryPixels = s.gram;
    CHECK(std::any_of(s.gram.begin(), s.gram.end(), [](auto c) { return c != 0x1082; }));
    clearTransfers();
    displayScene(core, scene);
    CHECK(s.transfers.empty() && s.gram == recoveryPixels);
    // If PWM rejects the initial policy, retry the recovery frame at that level.
    displayBegin();
    s.failBacklight = true;
    s.backlightLevels.clear();
    CHECK(displayBrightness(10) == flint::Error::source_unavailable);
    s.failBacklight = false;
    clearTransfers();
    displayScene(core, scene);
    CHECK(s.backlightLevels == (std::vector<unsigned>{10, 10}));
    CHECK(displayVisible() && s.gram == recoveryPixels && s.pixelWrites == 40);
    s.failAllocation = false;
    s.noPsram = false;
    clearTransfers();
    displayBegin();
    const int enableTransfer = s.attempts; // The panel is initialized; DISPON follows the fill.
    CHECK(hasCommand(0x29));
    clearTransfers();
    displayScene(core, scene);
    CHECK(s.pixelBytes == 280 * 240 * 2);
    const int deferredEnable = s.attempts + 1; // Full scene followed by DISPON.

    // A transient window, row or DISPON failure must not disable rendering for this boot.
    core.paint(scene, canvas);
    for (const int failure : {1, 6, enableTransfer}) {
        clearTransfers();
        s.failTransfer = failure;
        displayBegin();
        CHECK(!hasCommand(0x29));
        if (failure == enableTransfer) {
            // A second failed DISPON must not cache the still invisible scene.
            clearTransfers();
            s.failTransfer = deferredEnable;
            displayScene(core, scene);
            CHECK(s.attempts == deferredEnable && !hasCommand(0x29));
        }
        s.failTransfer = 0;
        clearTransfers();
        displayScene(core, scene);
        CHECK(s.pixelBytes == 280 * 240 * 2 && s.gram == expected);
        CHECK(!s.transfers.back().data && s.transfers.back().bytes == std::vector<uint8_t>{0x29});
        clearTransfers();
        displayScene(core, scene);
        CHECK(s.transfers.empty());
    }

    // Recovery can be the first complete frame, even without a framebuffer.
    clearTransfers();
    s.failAllocation = true;
    s.failTransfer = 6;
    displayBegin();
    CHECK(s.gram == recoveryPixels && hasCommand(0x29));
    // Storage failure can bypass Core::begin (no brightness callback).
    displayRecovery("Storage unavailable");
    CHECK(displayVisible() && s.light == 100);
    s.failAllocation = false;
    s.failTransfer = 0;
    displayBegin();

    // Exercise both union members repeatedly with a full scene payload. The
    // cached scene must survive unchanged frames and be rebuilt after DMA/recovery.
    FlintRender::Scene dense;
    FlintRender::rect(dense, 0, 0, 280, 240, 0x0842);
    for (int i = 1; i < FlintRender::MaxOps - 1; ++i)
        FlintRender::rect(dense, 8 * i, 8 + i, 7, 5, 0x07e0);
    std::array<uint8_t, FlintRender::MaxData> text;
    text.fill('A');
    FlintRender::Op label;
    label.kind = FlintRender::Text;
    label.y = 120;
    label.color = 0xffff;
    CHECK(dense.add(label, text.data(), text.size()));
    CHECK(dense.count == FlintRender::MaxOps && dense.used == FlintRender::MaxData);
    const int denseAllocations = s.allocations;
    for (int i = 0; i < 20; ++i) {
        dense.data[i] = uint8_t('B' + i);
        dense.ops[1].x = int16_t(8 + i);
        core.paint(dense, canvas);
        clearTransfers();
        displayScene(core, dense);
        CHECK(s.gram == expected);
        clearTransfers();
        displayScene(core, dense);
        CHECK(s.transfers.empty());
        if (i % 4 == 0) {
            displayRecovery("Test error");
            clearTransfers();
            displayScene(core, dense);
            CHECK(s.pixelBytes == 280 * 240 * 2 && s.gram == expected);
        }
        CHECK(s.allocations == denseAllocations);
    }

    // Compare narrow updates with the full renderer, including a partial last stripe.
    struct Update {
        int width;
        size_t writes;
    };
    constexpr Update updates[]{{1, 1}, {13, 2}, {140, 20}, {279, 40}};
    for (const auto [width, writes] : updates) {
        FlintRender::Scene strip;
        FlintRender::rect(strip, 0, 0, 280, 240, 0x0842);
        FlintRender::rect(strip, 1, 0, width, 240, 0x07e0);
        FlintRender::text(strip, 1, 90, "FlinT", 0xffff);
        displayScene(core, strip);
        strip.ops[1].color = 0xf800;
        core.paint(strip, canvas);
        clearTransfers();
        displayScene(core, strip);
        CHECK(s.pixelBytes == size_t(width * 240 * 2) && s.gram == expected);
        CHECK(s.pixelWrites == writes);
        for (size_t i = 5; i + 1 < s.transfers.size(); ++i)
            CHECK(s.transfers[i].bytes.size() % 4 == 0);
        CHECK(s.allocations == denseAllocations);
    }

    // A sliding panel changes a narrow strip even though its bounds are almost full-screen.
    FlintRender::Scene drawer;
    FlintRender::rect(drawer, 0, 0, 280, 240, 0x0842);
    FlintRender::rect(drawer, 40, 0, 240, 240, 0x2105);
    displayScene(core, drawer);
    drawer.ops[1].x = 20;
    drawer.ops[1].w = 260;
    core.paint(drawer, canvas);
    clearTransfers();
    displayScene(core, drawer);
    CHECK(s.gram == expected && s.allocations == denseAllocations);
    std::cout << "Sliding panel: " << s.pixelBytes << " SPI pixel bytes, " << s.pixelWrites
              << " writes\n";
    CHECK(s.pixelBytes == 20 * 240 * 2 && s.pixelWrites == 3);

    // Slide both ways, with moving labels and icons over a constant panel background.
    // Verify each frame against a full repaint, including the final partial band.
    const auto swipe = [&](bool reuse) {
        const int initialAllocations = s.allocations;
        size_t bytes = 0;
        uint64_t first = 0;
        for (int step = 0; step <= 30; ++step) {
            const int x = 5 * std::abs(step - 15);
            FlintRender::Scene menu;
            FlintRender::rect(menu, 0, 0, 280, 240, 0x0842);
            FlintRender::rect(menu, x, 1, 280, 239, 0x2105);
            for (int y : {16, 96, 176}) {
                FlintRender::rect(menu, x + 12, y, 17, 19, 0x07e0);
                FlintRender::text(menu, x + 36, y + 16, "FlinT", 0xffff);
            }
            core.paint(menu, canvas);
            clearTransfers();
            displayScene(core, menu);
            CHECK(s.gram == expected && s.allocations == initialAllocations);
            if (step)
                bytes += s.pixelBytes;
            else
                first = shiftedFrames();
        }
        CHECK(shiftedFrames() == first + (reuse ? 30 : 0));
        return bytes;
    };
    const auto swipeBytes = swipe(true);

    // The underlying operation changes but the panel is fully covered.
    FlintRender::rect(drawer, 0, 0, 280, 240, 0x2105);
    displayScene(core, drawer);
    drawer.ops[1].x = 10;
    drawer.ops[1].color = 0x07e0;
    core.paint(drawer, canvas);
    clearTransfers();
    displayScene(core, drawer);
    CHECK(s.transfers.empty() && s.gram == expected);

    // Two non-overlapping updates at opposite corners, including a short last band.
    FlintRender::Scene corners;
    FlintRender::rect(corners, 0, 0, 280, 240, 0x0842);
    FlintRender::rect(corners, 1, 1, 13, 9, 0x07e0);
    FlintRender::rect(corners, 271, 237, 9, 3, 0x07e0);
    displayScene(core, corners);
    const auto changeCorners = [&] {
        corners.ops[1].color ^= 0xffff;
        corners.ops[2].color ^= 0xffff;
        core.paint(corners, canvas);
        clearTransfers();
        displayScene(core, corners);
    };
    changeCorners();
    CHECK(s.gram == expected && s.transfers.size() == 12 && s.pixelWrites == 2);
    CHECK(s.pixelBytes <= (13 * 12 + 9 * 6) * 2);
    // A failure in the second window must invalidate the entire comparison buffer,
    // even when the first window already made it to GRAM.
    for (const int failure : {7, 12}) {
        s.failTransfer = failure;
        changeCorners();
        CHECK(s.gram != expected && s.pixelBytes > 280 * 240 * 2);
        s.failTransfer = 0;
        clearTransfers();
        displayScene(core, corners);
        CHECK(s.gram == expected && s.pixelBytes == 280 * 240 * 2);
    }

    const auto changeRects = [&](FlintRender::Scene &update) {
        displayScene(core, update);
        for (int i = 1; i < update.count; ++i)
            update.ops[i].color = 0xf800;
        core.paint(update, canvas);
        clearTransfers();
        displayScene(core, update);
        CHECK(s.gram == expected && s.allocations == denseAllocations);
    };

    // Nine scattered changes must fit within eight windows without sending the full area.
    FlintRender::Scene scattered;
    FlintRender::rect(scattered, 0, 0, 280, 240, 0x0842);
    for (int i = 0; i < 9; ++i)
        FlintRender::rect(scattered, i % 2 ? 271 : 0, i * 28, 9, 3, 0x07e0);
    changeRects(scattered);
    const auto windows = (s.transfers.size() - s.pixelWrites) / 5;
    CHECK(windows > 1 && windows <= 8 && s.transfers.size() == 5 * windows + s.pixelWrites);
    CHECK(s.pixelBytes < 280 * 227 * 2);

    // Saving 600 pixels in the middle band cannot pay for two extra windows.
    FlintRender::Scene denseBands;
    FlintRender::rect(denseBands, 0, 0, 280, 240, 0x0842);
    FlintRender::rect(denseBands, 0, 0, 280, 6, 0x07e0);
    FlintRender::rect(denseBands, 0, 6, 180, 6, 0x07e0);
    FlintRender::rect(denseBands, 0, 12, 280, 6, 0x07e0);
    changeRects(denseBands);
    CHECK(s.pixelBytes == 280 * 18 * 2 && s.pixelWrites == 3 && s.transfers.size() == 5 + 3);

    // A 237-pixel window fits only six aligned rows per write, versus seven at width 240.
    // Saving 612 pixels by splitting would add a window and five extra pixel writes.
    FlintRender::Scene oddWidth;
    FlintRender::rect(oddWidth, 0, 0, 280, 240, 0x0842);
    FlintRender::rect(oddWidth, 0, 0, 240, 6, 0x07e0);
    FlintRender::rect(oddWidth, 0, 6, 237, 204, 0x07e0);
    changeRects(oddWidth);
    CHECK(s.pixelBytes == 240 * 210 * 2 && s.pixelWrites == 30 && s.transfers.size() == 5 + 30);

    // Fixed edges and a label can change in one wide dirty area without motion.
    FlintRender::Scene fixed;
    FlintRender::rect(fixed, 0, 0, 280, 240, 0x0842);
    for (int x : {13, 133, 255})
        FlintRender::rect(fixed, x, 50, 12, 132, 0x07e0);
    displayScene(core, fixed);
    for (int i = 1; i < fixed.count; ++i)
        fixed.ops[i].color ^= 0xffff;
    const auto stationaryShifts = shiftedFrames();
    clearTransfers();
    displayScene(core, fixed);
    core.paint(fixed, canvas);
    CHECK(s.gram == expected && shiftedFrames() == stationaryShifts);
    const auto fixedWindows = (s.transfers.size() - s.pixelWrites) / 5;
    CHECK(fixedWindows == 3 && s.pixelBytes == 3 * 12 * 132 * 2);

    shiftTests(core, canvas, expected);
    commitTests(core, canvas, expected, true);

    // Loss of just the optional PSRAM copy must not consume internal heap or disable updates.
    s.failAllocationAt = s.allocations + 2;
    displayBegin();
    CHECK(s.allocations == s.failAllocationAt);
    s.failAllocationAt = 0;
    drawer.count = 2;
    displayScene(core, drawer);
    drawer.ops[1].x = 20;
    core.paint(drawer, canvas);
    clearTransfers();
    displayScene(core, drawer);
    CHECK(s.gram == expected && s.pixelBytes == 270 * 240 * 2);
    const auto fallbackBytes = swipe(false);
    commitTests(core, canvas, expected, false);
    std::cout << "30 menu frames: " << swipeBytes << " SPI pixel bytes vs " << fallbackBytes
              << " with a single dirty rectangle\n";
    // The narrow edge between labels must not inherit the width of the previous label.
    CHECK(swipeBytes < fallbackBytes / 6);
    s.noPsram = false;
    dimmingTests(core);
    idleTests(core, canvas, expected);
    s.noPsram = true;
    idleTests(core, canvas, expected);

    // Safe start runs before packages and the brightness policy are available.
    FlintRender::Scene fresh;
    FlintRender::rect(fresh, 0, 0, 280, 240, 0x2345);
    const auto checkFirstFrame = [&](unsigned level) {
        clearTransfers();
        s.backlightLevels.clear();
        CHECK(displayBrightness(level) == flint::Error::ok);
        CHECK(s.backlightLevels.empty() && !s.light && !displayVisible());
        displayScene(core, fresh);
        CHECK(s.pixelWrites == 40 && displayVisible() && s.light == level);
        CHECK(s.backlightLevels == std::vector<unsigned>{level});
        CHECK(s.backlightAtTransfer == s.attempts);
        CHECK(
            std::all_of(s.gram.begin(), s.gram.end(), [](auto color) { return color == 0x2345; }));
        CHECK(displayOff());
    };
    CHECK(displayOff());
    for (bool fallback : {false, true}) {
        s.noPsram = fallback;
        displayBegin();
        clearTransfers();
        s.backlightLevels.clear();
        CHECK(displaySafeStartPrompt());
        CHECK(s.pixelWrites == 40 && s.backlightAtTransfer == s.attempts);
        CHECK(s.backlightLevels == std::vector<unsigned>{10});
        CHECK(!displayInRecovery());
        for (int baseline : {32, 57, 81, 105, 140, 165, 189, 213}) {
            int count = 0;
            for (int y = baseline - 18; y <= baseline + 4; ++y)
                for (int x = 0; x < 280; ++x)
                    if (s.gram[y * 280 + x] != 0x1082) {
                        CHECK(x >= 20 && x < 260);
                        ++count;
                    }
            CHECK(count > 80);
        }
        CHECK(displayOff());
        checkFirstFrame(65);
        displayBegin();
        clearTransfers();
        s.failTransfer = 26; // First half of the bilingual prompt is already in GRAM.
        CHECK(!displaySafeStartPrompt() && !displayVisible() && s.pixelWrites == 20);
        s.failTransfer = 0;
        checkFirstFrame(45);
        displayBegin();
        s.failBacklight = true;
        CHECK(!displaySafeStartPrompt() && !displayVisible());
        s.failBacklight = false;
        checkFirstFrame(10);
    }
}
} // namespace

esp_err_t spi_bus_initialize(int host, const spi_bus_config_t *config, int dma) {
    auto &s = fake();
    CHECK(host == SPI2_HOST && dma == SPI_DMA_CH_AUTO && !s.bus);
    if (s.failBus)
        return ESP_FAIL;
    s.bus = true;
    s.busConfig = *config;
    return ESP_OK;
}
esp_err_t spi_bus_add_device(
    int, const spi_device_interface_config_t *config, spi_device_handle_t *device) {
    if (fake().failDevice)
        return ESP_FAIL;
    fake().deviceConfig = *config;
    *device = new spi_device_t;
    return ESP_OK;
}
esp_err_t spi_bus_remove_device(spi_device_handle_t device) {
    ++fake().deviceRemovals;
    delete device;
    return ESP_OK;
}
esp_err_t spi_bus_free(int) {
    fake().bus = false;
    ++fake().busFrees;
    return ESP_OK;
}
esp_err_t spi_device_transmit(spi_device_handle_t, spi_transaction_t *transaction) {
    auto &s = fake();
    ++s.ioTime;
    if (++s.attempts == s.failTransfer)
        return ESP_FAIL;
    const auto *bytes = (transaction->flags & SPI_TRANS_USE_TXDATA)
        ? transaction->tx_data
        : static_cast<const uint8_t *>(transaction->tx_buffer);
    const auto size = transaction->length / 8;
    CHECK(size && size <= size_t(s.busConfig.max_transfer_sz) && transaction->length % 8 == 0);
    s.transfers.push_back({s.dc, {bytes, bytes + size}});
    if (!s.dc) {
        CHECK(size == 1);
        s.command = bytes[0];
        if (s.command == 0x2c) {
            s.x = s.x0;
            s.y = s.y0;
        }
    } else if (s.command == 0x2a || s.command == 0x2b) {
        CHECK(size == 4);
        const int first = (bytes[0] << 8) | bytes[1], last = (bytes[2] << 8) | bytes[3];
        if (s.command == 0x2a) {
            s.x0 = first;
            s.x1 = last;
        } else {
            s.y0 = first;
            s.y1 = last;
        }
    } else if (s.command == 0x2c) {
        CHECK(size % 2 == 0);
        // Small transfers use inline TX data. Every larger stripe, including
        // boot and recovery, must reuse one word-aligned staging address.
        if (size > sizeof(transaction->tx_data)) {
            CHECK(reinterpret_cast<std::uintptr_t>(bytes) % 4 == 0);
            if (!s.stripe)
                s.stripe = bytes;
            CHECK(bytes == s.stripe);
        }
        ++s.pixelWrites;
        s.pixelBytes += size;
        for (size_t i = 0; i < size; i += 2) {
            CHECK(s.x >= 20 && s.x < 300 && s.y >= 0 && s.y < 240 && s.y <= s.y1);
            s.gram[s.y * 280 + s.x - 20] = uint16_t((bytes[i] << 8) | bytes[i + 1]);
            if (++s.x > s.x1) {
                s.x = s.x0;
                ++s.y;
            }
        }
    }
    return ESP_OK;
}
esp_err_t gpio_config(const gpio_config_t *config) {
    CHECK(config->pin_bit_mask == ((1ULL << 4) | (1ULL << 8)));
    CHECK(config->mode == GPIO_MODE_OUTPUT);
    return ESP_OK;
}
esp_err_t gpio_set_level(gpio_num_t pin, uint32_t value) {
    if (pin == 4)
        fake().dc = value != 0;
    else {
        CHECK(pin == 8);
        fake().resetLevels.push_back(value);
    }
    return ESP_OK;
}
esp_err_t deviceBacklight(unsigned percent) {
    auto &s = fake();
    ++s.ioTime;
    CHECK(percent <= 100);
    s.backlightLevels.push_back(percent);
    ++s.backlightCalls;
    s.backlightAtTransfer = s.attempts;
    if (s.failBacklight)
        return ESP_FAIL;
    s.light = percent;
    return ESP_OK;
}
void vTaskDelay(TickType_t ticks) {
    fake().delays.push_back(ticks);
}
void *heap_caps_malloc(size_t size, uint32_t caps) {
    auto &s = fake();
    ++s.allocations;
    CHECK(size == 280 * 240 * 2);
    if (s.failAllocation || s.allocations == s.failAllocationAt ||
        (s.noPsram && (caps & MALLOC_CAP_SPIRAM)))
        return nullptr;
    return std::malloc(size);
}
void heap_caps_free(void *buffer) {
    ++fake().frees;
    std::free(buffer);
}

int main(int argc, char **argv) {
    try {
        if (argc == 3) {
            settingsTests(argv[1], argv[2]);
            return 0;
        }
        CHECK(argc == 1);
        driverTests();
        displayTests();
        std::cout
            << "ST7789 initialization, RGB565, dirty regions, recovery and failures: passed\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
