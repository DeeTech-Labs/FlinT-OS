#include "modules/cst816/cst816.h"
#include "core/bridge.h"
#include "driver/gpio.h"
#include "hardware/i2c.h"
#include "hardware/peripherals.h"
#include "input/touch.h"
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <vector>

#define CHECK(value)                                                                               \
    do {                                                                                           \
        if (!(value)) {                                                                            \
            std::fprintf(stderr, "line %d: %s\n", __LINE__, #value);                               \
            std::abort();                                                                          \
        }                                                                                          \
    } while (false)

namespace {
int operation{}, failAt{}, buses{}, devices{}, handlers{}, wakes{};
uint8_t chip = 0xb5;
std::array<uint8_t, 5> contact{};
unsigned reports{}, notifications{};
bool irqPending{}, irqDuringRead{}, drainDuringRead{}, blankDuringRead{};
bool queueFull{}, busAvailable{true};
uint64_t generation{};
uint64_t launcherPrevious{}, launcherAt{};
std::vector<flint::InputEvent> events;
void (*irq)(void *){};
void *irqContext{};
esp_err_t result() {
    return ++operation == failAt ? ESP_ERR_TIMEOUT : ESP_OK;
}
void wake(void *value) {
    CHECK(value == &wakes);
    ++wakes;
}
} // namespace
esp_err_t i2c_new_master_bus(const i2c_master_bus_config_t *, i2c_master_bus_handle_t *out) {
    auto e = result();
    if (!e) {
        *out = &buses;
        ++buses;
    }
    return e;
}
esp_err_t i2c_del_master_bus(i2c_master_bus_handle_t) {
    --buses;
    return ESP_OK;
}
esp_err_t i2c_master_bus_add_device(
    i2c_master_bus_handle_t, const i2c_device_config_t *config, i2c_master_dev_handle_t *out) {
    CHECK(config->device_address == 0x15);
    auto e = result();
    if (!e) {
        *out = &devices;
        ++devices;
    }
    return e;
}
esp_err_t i2c_master_bus_rm_device(i2c_master_dev_handle_t) {
    --devices;
    return ESP_OK;
}
esp_err_t i2c_master_transmit(
    i2c_master_dev_handle_t, const uint8_t *data, size_t size, int timeout) {
    CHECK(size == 2 && data[0] == 0xfa && data[1] == 0x20 && timeout == 5);
    return result();
}
esp_err_t i2c_master_transmit_receive(i2c_master_dev_handle_t, const uint8_t *data, size_t size,
    uint8_t *out, size_t count, int timeout) {
    CHECK(size == 1 && timeout == 5);
    auto e = result();
    if (e)
        return e;
    if (data[0] == 0xa7) {
        CHECK(count == 1);
        *out = chip;
    } else {
        CHECK(data[0] == 2 && count == 5);
        if (touchReady())
            CHECK(touchBusy()); // Core checks for idle work during the worker's I2C transfer.
        std::memcpy(out, contact.data(), count);
        ++reports;
        if (irqDuringRead) {
            irqDuringRead = false;
            irq(irqContext);
        }
        if (blankDuringRead) {
            blankDuringRead = false;
            touchSetMode(TouchMode::blocked);
            touchSetMode(TouchMode::active);
        }
        if (drainDuringRead) {
            drainDuringRead = false;
            // Simulate the Core task running while the hardware worker waits on I2C.
            touchPublishGeneration();
            touchMaintain();
            launcherPrevious = 0; // The next tick closes the handoff window.
        }
    }
    return ESP_OK;
}
esp_err_t gpio_config(const gpio_config_t *config) {
    if (config->pin_bit_mask == (1ULL << 14))
        CHECK(config->mode == GPIO_MODE_INPUT && config->pull_up_en == GPIO_PULLUP_ENABLE);
    return result();
}
esp_err_t gpio_set_level(gpio_num_t, int) {
    return result();
}
esp_err_t gpio_intr_disable(gpio_num_t) {
    return ESP_OK;
}
esp_err_t gpio_intr_enable(gpio_num_t) {
    return result();
}
esp_err_t gpio_set_intr_type(gpio_num_t pin, int trigger) {
    CHECK(pin == 14 && trigger == GPIO_INTR_NEGEDGE);
    return result();
}
esp_err_t gpio_install_isr_service(int) {
    return result();
}
esp_err_t gpio_isr_handler_add(gpio_num_t, void (*fn)(void *), void *arg) {
    auto e = result();
    if (!e) {
        irq = fn;
        irqContext = arg;
        ++handlers;
    }
    return e;
}
esp_err_t gpio_isr_handler_remove(gpio_num_t) {
    --handlers;
    irq = nullptr;
    return ESP_OK;
}

i2c_master_bus_handle_t deviceI2cBus() {
    return busAvailable ? &buses : nullptr;
}
void deviceHardwareWakeFromIsr() {
    ++notifications;
    irqPending = true;
}
void deviceRequestTouchProbe() {
    irqPending = true;
}
unsigned coreNotifications{};
void coreWake(uint32_t) {
    ++coreNotifications;
}
uint64_t coreRuntimeGeneration() {
    return generation;
}
bool coreContinuesLauncherTouch(uint64_t previous, uint64_t at) {
    return launcherPrevious && previous == launcherPrevious && at >= launcherAt;
}
flint::Error corePostInput(flint::InputEvent event) {
    if (queueFull)
        return flint::Error::quota_exceeded;
    events.push_back(event);
    return flint::Error::ok;
}

// Match serviceTouch(): an IRQ during the I2C transfer is handled on the next worker pass.
static void serviceTouch(uint64_t at) {
    if (irqPending) {
        irqPending = false;
        touchWorkerInterrupt();
    }
    touchWorkerMaintain(at);
}

static void checkIrqRate(uint64_t at) {
    using flint::InputKind;
    events.clear();
    const auto before = reports, wakesBefore = notifications;
    contact = {1, 0, 119, 1, 12};
    CHECK(!touchBusy());
    irq(irqContext);
    CHECK(touchBusy());
    serviceTouch(at);
    CHECK(reports == before + 1 && touchWorkerNextWake() == at + 16);

    contact = {1, 0x80, 119, 0, 90};
    for (unsigned i = 0; i < 64; ++i) {
        irq(irqContext);
        serviceTouch(at + i / 4);
    }
    CHECK(reports == before + 1 && touchWorkerNextWake() == at + 16);
    CHECK(notifications <= wakesBefore + 2);
    serviceTouch(at + 16);
    CHECK(reports == before + 2);

    // A new contact can arrive as the previous release is being read. Defer that IRQ
    // without losing it or immediately triggering another I2C read.
    contact = {};
    irqDuringRead = true;
    serviceTouch(at + 32);
    CHECK(irqPending && reports == before + 3);
    touchMaintain();
    CHECK(touchBusy()); // Release drained, but an IRQ arrived during its read.
    contact = {1, 0, 120, 0, 65};
    serviceTouch(at + 32);
    CHECK(reports == before + 3 && touchWorkerNextWake() == at + 48);
    serviceTouch(at + 48);
    contact = {};
    serviceTouch(at + 64); // A held contact is polled even if the release IRQ is missed.
    CHECK(reports == before + 5 && touchWorkerNextWake() == UINT64_MAX && !irqPending);
    touchMaintain();
    CHECK(!touchBusy());
    CHECK(events.size() == 5);
    CHECK(events[0].kind == InputKind::touch_down && events[1].kind == InputKind::touch_move);
    CHECK(events[2].kind == InputKind::touch_up && events[3].kind == InputKind::touch_down);
    CHECK(events[3].x == 65 && events[4].kind == InputKind::touch_up);
}

struct Reports {
    uint64_t at;
    void operator()(std::array<uint8_t, 5> data) {
        contact = data;
        if (touchWorkerNextWake() == UINT64_MAX)
            irq(irqContext);
        serviceTouch(at);
        at += 16;
    }
};
constexpr std::array<uint8_t, 5> down{1, 0, 119, 1, 12}, moved{1, 0x80, 119, 0, 90},
    invalid{2, 0, 0, 0, 0}, idle{};

static void checkLauncherTouch(Reports &report) {
    using flint::InputKind;
    events.clear();
    // The first frame of an ordinary runtime may span an entire tap.
    ++generation;
    touchPublishGeneration();
    CHECK(touchNextWake() == UINT64_MAX);
    report(down);
    report(idle);
    touchMaintain();
    CHECK(events.size() == 2 && events[0].generation == generation);
    CHECK(events[0].kind == InputKind::touch_down && events[1].kind == InputKind::touch_up);
    events.clear();

    // A whole tap can arrive while Core launches the previewed Apps panel.
    launcherPrevious = generation;
    launcherAt = report.at;
    report(down);
    report(idle);
    ++generation;
    touchPublishGeneration();
    touchMaintain();
    CHECK(events.size() == 2);
    CHECK(events[0].kind == InputKind::touch_down && events[0].generation == generation);
    CHECK(events[1].kind == InputKind::touch_up && events[1].generation == generation);
    CHECK(events[0].at == launcherAt && events[1].at == launcherAt + 16);
    events.clear();

    // The last old read can finish after the first drain. Only an accepted down
    // can carry that move or release past the end of the handoff window.
    for (const auto &last : {moved, idle}) {
        launcherPrevious = generation;
        launcherAt = report.at;
        report(down);
        ++generation;
        drainDuringRead = true;
        report(last);
        CHECK(!drainDuringRead && events.size() == 1 && events[0].generation == generation);
        if (last == moved)
            report(idle);
        touchMaintain();
        CHECK(events.size() == (last == moved ? 3u : 2u));
        CHECK(events[1].at == launcherAt + 16 && events[1].generation == generation);
        if (last == moved)
            CHECK(events[1].kind == InputKind::touch_move && events[1].x == 90);
        CHECK(events.back().kind == InputKind::touch_up && events.back().generation == generation);
        events.clear();
    }

    // A held contact (already delivered or queued before the cutoff) and a
    // broken contact must stay suppressed until an explicit release.
    for (const auto &first : {down, invalid}) {
        launcherPrevious = generation;
        report(first);
        launcherAt = report.at;
        report(moved);
        ++generation;
        touchPublishGeneration();
        report(down);
        report(idle);
        touchMaintain();
        CHECK(events.empty());
    }
    report(down);
    touchMaintain();
    CHECK(events.size() == 1 && events[0].kind == InputKind::touch_down);
    launcherPrevious = generation;
    launcherAt = report.at;
    report(moved);
    report(idle);
    ++generation;
    touchPublishGeneration();
    touchMaintain();
    CHECK(events.size() == 1);
    events.clear();

    // A bad sample after an accepted down must cancel, never complete a tap.
    launcherPrevious = generation;
    launcherAt = report.at;
    report(down);
    report(invalid);
    ++generation;
    touchPublishGeneration();
    report(moved);
    report(idle);
    touchMaintain();
    CHECK(events.size() == 2 && events[0].kind == InputKind::touch_down);
    CHECK(events[1].kind == InputKind::touch_cancel && events[1].generation == generation);
    events.clear();

    // Overflow invalidates even a timestamp-eligible tail.
    const auto overflows = touchQueueStats().overflows;
    launcherPrevious = generation;
    launcherAt = report.at;
    for (int i = 0; i < 10; ++i) {
        report(down);
        report(idle);
    }
    ++generation;
    touchPublishGeneration();
    touchMaintain();
    CHECK(touchQueueStats().overflows == overflows + 1 && events.empty());
    launcherPrevious = 0;
}

static void checkBlanking(Reports &report) {
    using flint::InputKind;
    events.clear();
    report(down);
    report(idle); // Both queued before the display went dark.
    touchSetMode(TouchMode::blocked);
    touchMaintain();
    CHECK(events.empty());
    const auto before = reports, notified = notifications;
    for (int i = 0; i < 20; ++i) {
        irq(irqContext);
        serviceTouch(report.at);
        report.at += 16;
    }
    CHECK(reports == before && notifications == notified && touchWorkerNextWake() == UINT64_MAX);
    touchSetMode(TouchMode::active);
    CHECK(irqPending);
    report(down);
    report(moved);
    report(idle);
    touchMaintain();
    CHECK(events.empty() && !touchBusy());
    report(down);
    touchMaintain();
    CHECK(events.size() == 1 && events.back().kind == InputKind::touch_down);
    touchSetMode(TouchMode::blocked);
    CHECK(events.size() == 2 && events.back().kind == InputKind::touch_cancel);
    serviceTouch(report.at);
    report.at += 16;
    CHECK(touchWorkerNextWake() == UINT64_MAX);
    touchSetMode(TouchMode::active);
    report(idle);
    touchMaintain();
    CHECK(!touchBusy() && events.size() == 2);

    // An old no-contact I2C result must not clear suppression after a wake.
    blankDuringRead = true;
    report(idle);
    CHECK(irqPending);
    report(down);
    report(idle);
    touchMaintain();
    CHECK(events.size() == 2);
    report(down);
    report(idle);
    touchMaintain();
    CHECK(events.size() == 4 && events[2].kind == InputKind::touch_down &&
        events[3].kind == InputKind::touch_up);
}

static void startRetry(uint64_t at) {
    CHECK(!touchReady() && touchWorkerNextWake() == at);
    CHECK(!handlers && !devices && !buses);
    const auto before = operation;
    touchWorkerInterrupt(); // A late IRQ must not bypass the recovery deadline.
    serviceTouch(at - 1);
    CHECK(operation == before && touchWorkerNextWake() == at);
    serviceTouch(at);
    CHECK(touchBusy() && !touchReady() && devices == 1 && !buses && !handlers);
    CHECK(touchWorkerNextWake() == at + 10);
    serviceTouch(at + 10);
    CHECK(touchWorkerNextWake() == at + 210);
}

static void checkDoubleTap(Reports &report) {
    events.clear();
    touchSetMode(TouchMode::wakeOnly);
    const auto initial = coreNotifications;
    report(down); // Already held at shutdown: require release before arming.
    CHECK(touchWorkerNextWake() == UINT64_MAX);
    report(idle);
    const auto tap = [&](unsigned duration = 32, unsigned offset = 0) {
        auto point = down;
        point[2] += offset;
        for (unsigned ms = 0; ms < duration; ms += 16)
            report(point);
        report(idle);
        CHECK(touchWorkerNextWake() == UINT64_MAX);
    };
    tap();
    CHECK(!touchTakeDoubleTap() && coreNotifications == initial);
    const auto count = reports;
    report.at += 60000;
    serviceTouch(report.at);
    CHECK(reports == count && touchWorkerNextWake() == UINT64_MAX);

    const auto pair = [&](unsigned duration, unsigned gap, unsigned offset, bool expected) {
        report.at += 500;
        const auto before = coreNotifications;
        tap(duration);
        report.at += gap - 16;
        tap(32, offset);
        CHECK(touchTakeDoubleTap() == expected && !touchTakeDoubleTap());
        CHECK(coreNotifications == before + unsigned(expected));
        touchMaintain();
        CHECK(events.empty());
    };
    pair(16, 80, 0, false);
    pair(32, 48, 24, true);
    pair(192, 320, 0, true);
    pair(208, 100, 0, false);
    pair(32, 47, 0, false);
    pair(32, 321, 0, false);
    pair(32, 80, 25, false);
    for (unsigned distance : {8, 9}) {
        report.at += 500;
        report(down);
        auto point = down;
        point[2] += distance;
        report(point);
        report(down);
        report(idle);
        report.at += 64;
        tap();
        CHECK(touchTakeDoubleTap() == (distance == 8));
    }

    // A swipe back to the origin, a lost sample or an invalid contact cancels the pair.
    auto farRelease = moved;
    farRelease[1] = 0x40;
    for (auto bad : {moved, invalid, down, farRelease}) {
        report.at += 500;
        tap();
        report.at += 64;
        report(down);
        if (bad == down)
            report.at += 40;
        report(down);
        report(bad);
        report(down);
        report(idle);
        CHECK(!touchTakeDoubleTap());
    }
    report.at += 500;
    for (int i = 0; i < 14; ++i)
        report(down);
    CHECK(touchWorkerNextWake() == UINT64_MAX);
    report(idle);

    // A PWR wake between contacts or before the owner drains a completed pair.
    for (bool complete : {false, true}) {
        tap();
        if (complete) {
            report.at += 64;
            tap();
        }
        touchSetMode(TouchMode::blocked);
        CHECK(!touchTakeDoubleTap());
        touchSetMode(TouchMode::active);
        report(down);
        report(moved);
        report(idle);
        touchMaintain();
        CHECK(events.empty());
        touchSetMode(TouchMode::wakeOnly);
        report(idle);
        tap();
        CHECK(!touchTakeDoubleTap());
        report.at += 500;
    }

    // Reset while waiting for the second tap. The first report after reset is a probe.
    tap();
    report.at += 64;
    failAt = operation + 1;
    const auto failure = report.at;
    report(down);
    startRetry(failure + 1000);
    report.at = failure + 1210;
    report(idle);
    tap();
    CHECK(!touchTakeDoubleTap());
    report.at += 64;
    report(down);
    report(down);
    blankDuringRead = true;
    report(idle);
    CHECK(!touchTakeDoubleTap());
    report(down);
    report(idle);
    touchMaintain();
    CHECK(events.empty() && !touchBusy());
    tap();
    touchMaintain();
    CHECK(events.size() == 2 && events.front().kind == flint::InputKind::touch_down &&
        events.back().kind == flint::InputKind::touch_up);
}

static void checkRelease(Reports &report, const char *temp, const char *factory) {
    using namespace flint;
    namespace fs = std::filesystem;
    const auto path = fs::path(temp) /
        ("cst816-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    CHECK(fs::create_directories(path));
    {
        Platform platform;
        platform.monotonic = [&] { return report.at; };
        platform.system_ui = true;
        platform.read_only_factory = true;
        Core core(path.string(), factory, platform);
        CHECK(core.begin() == Error::ok);
        core.tick();
        generation = core.runtime().generation();
        touchPublishGeneration();
        events.clear();
        const auto shows = [&](std::string_view label) {
            FlintRender::Scene scene;
            CHECK(core.scene(scene) == Error::ok);
            return std::string_view(reinterpret_cast<const char *>(scene.data), scene.used)
                       .find(label) != std::string_view::npos;
        };
        const auto flush = [&] {
            touchMaintain();
            for (const auto &event : events)
                CHECK(core.postInput(event) == Error::ok);
            events.clear();
            core.tick();
        };
        const auto gesture = [&](int16_t x, int16_t y, int16_t endX, int16_t endY) {
            events.push_back({InputKind::touch_down, 0, generation, x, y, 0, report.at});
            events.push_back({InputKind::touch_up, 0, generation, endX, endY, 0, report.at});
            flush();
        };
        gesture(142, 10, 150, 90);
        gesture(210, 80, 60, 80);
        gesture(188, 130, 188, 130);
        CHECK(shows("Touch locked"));

        // Spark swaps axes and mirrors logical Y. Raw (59,24) is the leftmost
        // point on Unlock at (24,180). No move arrives before the final UP.
        const auto hold = [&] {
            report({1, 0, 59, 0, 24});
            flush();
            for (int i = 1; i < 125; ++i)
                report({1, 0x80, 59, 0, 24});
            flush();
            CHECK(shows("Release"));
        };
        hold();
        report({1, 0x40, 59, 0, 23}); // One pixel outside the button.
        flush();
        CHECK(shows("Touch locked"));
        hold();
        report({1, 0x40, 50, 0, 24}); // Inside, but more than eight pixels away.
        flush();
        CHECK(shows("Touch locked"));
        hold();
        report({1, 0x40, 240, 0, 24}); // Invalid raw X cancels instead of unlocking.
        flush();
        CHECK(shows("Touch locked"));
        report(idle);
        flush();
        hold();
        report({1, 0x40, 55, 0, 28}); // Inside, exactly eight pixels away.
        flush();
        CHECK(shows("Flashlight"));
    }
    fs::remove_all(path);

    // A quick swipe can fit entirely between two reads. Preserve the real endpoint,
    // including a valid origin, and ignore stale coordinate bytes with zero contacts.
    for (bool explicitUp : {true, false}) {
        report(down);
        const auto at = report.at;
        report({uint8_t(explicitUp), 0x40, 239, 0, 0});
        report(idle);
        touchMaintain();
        CHECK(events.size() == 2 && events.back().kind == InputKind::touch_up);
        CHECK(events.back().at == at && events.back().x == (explicitUp ? 0 : 268) &&
            events.back().y == (explicitUp ? 0 : 120));
        events.clear();
    }
}

static void checkRecovery(Reports report) {
    using flint::InputKind;
    events.clear();
    report(down);
    touchMaintain();
    const auto failedAt = report.at;
    failAt = operation + 1;
    report(moved);
    queueFull = true;
    touchMaintain();
    CHECK(events.size() == 1 && touchBusy() && touchNextWake() == 0);
    queueFull = false;
    touchMaintain();
    CHECK(events.size() == 2 && events.back().kind == InputKind::touch_cancel);
    CHECK(!touchBusy() && touchNextWake() == UINT64_MAX);

    startRetry(failedAt + 1000);
    ++generation;
    touchPublishGeneration();
    serviceTouch(failedAt + 1210); // Finger still held after the reset.
    CHECK(touchReady() && devices == 1 && handlers == 1 && !buses);
    touchMaintain();
    CHECK(touchBusy() && events.size() == 2);
    report.at = failedAt + 1226;
    report(idle);
    report(down);
    report(idle);
    touchMaintain();
    CHECK(events.size() == 4 && events[2].kind == InputKind::touch_down);
    CHECK(events[2].generation == generation && events[3].kind == InputKind::touch_up);
    CHECK(!touchBusy() && touchWorkerNextWake() == UINT64_MAX);

    // Three malformed reports stop acquisition. A successful ID check alone must
    // not replenish the retry budget if the reports remain malformed.
    report(down);
    report(invalid);
    report(invalid);
    CHECK(touchReady());
    report(invalid);
    touchMaintain();
    CHECK(events.size() == 6 && events.back().kind == InputKind::touch_cancel);
    auto lastFailure = report.at - 16;
    for (const auto delay : {1000, 2000, 4000}) {
        startRetry(lastFailure + delay);
        report.at = lastFailure + delay + 210;
        report(invalid);
        CHECK(!touchReady());
        report(invalid);
        report(invalid);
        lastFailure = report.at - 16;
    }
    touchMaintain();
    CHECK(events.size() == 6 && !touchBusy() && !touchReady());
    CHECK(!buses && !handlers && !devices && touchWorkerNextWake() == UINT64_MAX);
    const auto before = operation;
    serviceTouch(lastFailure + 60000);
    CHECK(operation == before && touchWorkerNextWake() == UINT64_MAX);
}

static void checkFirstGesture(const char *temp, const char *factory) {
    using flint::InputKind;
    contact = {};
    busAvailable = false;
    CHECK(!touchWorkerBegin()); // Never create a private bus on the shared pins.
    const auto first = touchWorkerNextWake();
    CHECK(first != UINT64_MAX && !touchBusy() && !buses);
    busAvailable = true;
    failAt = operation + 1; // Device registration fails.
    serviceTouch(first);
    startRetry(first + 2000);
    chip = 0;
    serviceTouch(first + 2210); // The controller returns an invalid chip ID.
    CHECK(!touchReady() && !touchBusy());
    chip = 0xb5;
    startRetry(first + 6210);
    const auto readyAt = touchWorkerNextWake();
    serviceTouch(readyAt); // Initial idle read before Core launches its first runtime.
    CHECK(touchReady() && touchWorkerNextWake() == UINT64_MAX);
    CHECK(touchBusy()); // Unread report without a held contact or pending IRQ.
    generation = 1;
    CHECK(touchBegin());
    touchMaintain();
    CHECK(events.empty() && !touchBusy());

    Reports report{readyAt + 500};
    report(down);
    report(moved);
    report({});
    touchMaintain();
    CHECK(events.size() == 3);
    CHECK(events[0].kind == InputKind::touch_down && events[0].x == 268 && events[0].y == 120);
    CHECK(events[1].kind == InputKind::touch_move && events[1].x == 90);
    CHECK(events[2].kind == InputKind::touch_up && events[2].generation == generation);

    // Core::tick can change the runtime after the last drain, just before Core sleeps.
    CHECK(touchNextWake() == UINT64_MAX);
    ++generation;
    if (touchNextWake() == 0)
        touchMaintain();
    CHECK(touchNextWake() == UINT64_MAX);
    report(down);
    report({});
    touchMaintain();
    CHECK(events.size() == 5 && events[3].kind == InputKind::touch_down);
    CHECK(events[3].generation == generation && events[4].kind == InputKind::touch_up);
    events.clear();

    // Neither a held finger nor an invalid report proves the old contact ended.
    for (const auto &stale : {down, invalid}) {
        report(stale);
        ++generation;
        touchMaintain();
        CHECK(touchBusy()); // Suppressed until release, even with an empty FIFO.
        report(down);
        report({});
        touchMaintain();
        CHECK(events.empty());
    }
    report(down);
    touchMaintain();
    CHECK(touchBusy());
    CHECK(events.size() == 1 && events.back().kind == InputKind::touch_down);
    CHECK(events.back().generation == generation);
    report({});
    ++generation; // Release from the previous runtime cannot post an up to this one.
    touchMaintain();
    CHECK(events.size() == 1);
    checkLauncherTouch(report);
    report(down);
    touchMaintain();
    queueFull = true;
    report(idle);
    touchMaintain();
    CHECK(touchBusy() && touchNextWake() == 0); // Pending cancellation after release.
    queueFull = false;
    touchMaintain();
    CHECK(!touchBusy() && events.back().kind == InputKind::touch_cancel);
    checkBlanking(report);
    checkDoubleTap(report);
    checkRelease(report, temp, factory);
    checkIrqRate(report.at + 500);
    checkRecovery({report.at + 1000});
}

int main(int argc, char **argv) {
    CHECK(argc == 3);
    const flint::modules::Cst816Config config{.sda = 11, .scl = 10, .reset = 13, .interrupt = 14};
    flint::modules::Cst816 driver;
    flint::modules::TouchSample sample;
    CHECK(driver.read(sample) == ESP_ERR_INVALID_STATE);
    CHECK(driver.begin(config, wake, &wakes) == ESP_OK);
    const int beginOperations = operation;
    irq(irqContext);
    CHECK(wakes == 1);
    contact = {1, 0x80, 239, 1, 23};
    CHECK(driver.read(sample) == ESP_OK && sample.down && sample.x == 239 && sample.y == 279);
    contact[1] = 0x40;
    CHECK(driver.read(sample) == ESP_OK && !sample.down && sample.releasePoint && sample.x == 239 &&
        sample.y == 279);
    contact[0] = 0;
    CHECK(driver.read(sample) == ESP_OK && !sample.down && !sample.releasePoint);
    contact[1] = 0;
    CHECK(driver.read(sample) == ESP_OK && !sample.down);
    contact[0] = 2;
    CHECK(driver.read(sample) == ESP_ERR_INVALID_RESPONSE && !sample.down);
    contact[0] = 1;
    contact[1] = 0xc0;
    CHECK(driver.read(sample) == ESP_ERR_INVALID_RESPONSE);
    contact[0] = 0;
    CHECK(driver.read(sample) == ESP_OK && !sample.down);
    driver.stop();
    driver.stop();
    CHECK(!buses && !devices && !handlers);
    for (int n = 1; n <= beginOperations; ++n) {
        operation = 0;
        failAt = n;
        CHECK(driver.begin(config, wake, &wakes) == ESP_ERR_TIMEOUT);
        CHECK(!driver.ready() && !buses && !devices && !handlers);
    }
    failAt = 0;
    chip = 0;
    CHECK(driver.begin(config, wake, &wakes) == ESP_ERR_NOT_SUPPORTED);
    CHECK(!buses && !devices && !handlers);
    chip = 0xb5;
    auto shared = reinterpret_cast<void *>(uintptr_t(1));
    CHECK(driver.begin(config, wake, &wakes, shared) == ESP_OK && !buses);
    driver.stop();
    CHECK(!buses && !devices && !handlers);
    CHECK(driver.beginAsync(config, wake, &wakes, shared, 1000) == ESP_OK);
    CHECK(!driver.ready() && driver.nextInitWake() == 1010);
    CHECK(driver.maintainInit(1009) == ESP_ERR_INVALID_STATE);
    CHECK(driver.maintainInit(1010) == ESP_OK && !driver.ready());
    CHECK(driver.nextInitWake() == 1210);
    CHECK(driver.maintainInit(1209) == ESP_ERR_INVALID_STATE);
    CHECK(driver.maintainInit(1210) == ESP_OK && driver.ready());
    CHECK(driver.nextInitWake() == UINT64_MAX);
    driver.stop();
    auto invalid = config;
    invalid.scl = invalid.sda;
    CHECK(driver.begin(invalid, wake, &wakes) == ESP_ERR_INVALID_ARG);
    checkFirstGesture(argv[1], argv[2]);
    puts(
        "CST816 raw reports, IRQ dispatch, bounded I2C and partial initialization cleanup: passed");
}
