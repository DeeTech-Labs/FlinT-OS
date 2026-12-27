#include "input/touch.h"
#include "board/device_config.h"
#include "board/device_touch.h"
#include "core/bridge.h"
#include "cst816.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hardware/i2c.h"
#include "hardware/peripherals.h"
#include "hardware/touch_records.h"
#include "input/touch_state.h"
#include <array>
namespace {
static_assert(FLINT_TOUCH_TRANSFORM.width == FLINT_DESIGN_W &&
    FLINT_TOUCH_TRANSFORM.height == FLINT_DESIGN_H);
flint::modules::Cst816 controller;
flint::input::TouchState state;
using Raw = flint::hardware::RawTouch;
flint::hardware::TouchRecords records;
enum class Acquisition : uint8_t { idle, initializing, pending, reading };
Acquisition acquisition{};
bool ready{}, sampling{};
uint64_t generation{}, nextRead{};
unsigned invalidSamples{};
portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
flint::Error post(void *, flint::InputEvent event) {
    return corePostInput(event);
}
void IRAM_ATTR wake(void *) {
    // Coalesce edges until the worker starts the next transfer, even across worker passes.
    portENTER_CRITICAL_ISR(&lock);
    const bool notify = acquisition != Acquisition::pending;
    acquisition = Acquisition::pending;
    portEXIT_CRITICAL_ISR(&lock);
    if (notify)
        deviceHardwareWakeFromIsr();
}
} // namespace
// Hardware-worker entry points never invoke Core or Lua.
bool touchWorkerBegin() {
    const auto error = controller.beginAsync(
        FLINT_TOUCH_CONFIG, wake, nullptr, deviceI2cBus(), uint64_t(esp_timer_get_time() / 1000));
    portENTER_CRITICAL(&lock);
    ready = false;
    acquisition = error == ESP_OK ? Acquisition::initializing : Acquisition::idle;
    portEXIT_CRITICAL(&lock);
    sampling = false;
    nextRead = 0;
    return error == ESP_OK;
}
void touchWorkerInterrupt() {
    if (controller.ready())
        sampling = true;
}
uint64_t touchWorkerNextWake() {
    return sampling ? nextRead : controller.nextInitWake();
}
void touchWorkerMaintain(uint64_t at) {
    if (controller.nextInitWake() != UINT64_MAX) {
        if (at >= controller.nextInitWake()) {
            const auto error = controller.maintainInit(at);
            portENTER_CRITICAL(&lock);
            ready = controller.ready();
            if (error != ESP_OK)
                acquisition = Acquisition::idle;
            portEXIT_CRITICAL(&lock);
        }
        if (!controller.ready())
            return;
        sampling = true;
    }
    if (!sampling || at < nextRead)
        return;
    portENTER_CRITICAL(&lock);
    const auto acquisitionGeneration = generation;
    // An edge during the read may start a new contact just as this one ends.
    acquisition = Acquisition::reading;
    portEXIT_CRITICAL(&lock);
    flint::modules::TouchSample sample{};
    const auto error = controller.read(sample);
    int x = sample.x, y = sample.y;
    const bool valid = error == ESP_OK && (!sample.down || FLINT_TOUCH_TRANSFORM.map(x, y));
    portENTER_CRITICAL(&lock);
    records.push({at, acquisitionGeneration, x, y, valid, sample.down});
    if (acquisition == Acquisition::reading)
        acquisition = Acquisition::idle; // Preserve an IRQ received during the transfer.
    portEXIT_CRITICAL(&lock);
    coreWake(CoreWakeWork); // Notification only: raw input is interpreted on Core.
    invalidSamples = valid ? 0 : invalidSamples + 1;
    if ((error != ESP_OK && error != ESP_ERR_INVALID_RESPONSE) || invalidSamples >= 3) {
        controller.stop();
        sampling = false;
        portENTER_CRITICAL(&lock);
        ready = false;
        portEXIT_CRITICAL(&lock);
    } else
        sampling = sample.down || !valid;
    // Retain the earliest read time across idle IRQs without polling an idle controller.
    nextRead = at + 16;
}
bool touchBegin() {
    return touchReady();
}
bool touchReady() {
    portENTER_CRITICAL(&lock);
    const bool value = ready;
    portEXIT_CRITICAL(&lock);
    return value;
}
bool touchBusy() {
    if (state.busy())
        return true;
    portENTER_CRITICAL(&lock);
    const bool busy = acquisition != Acquisition::idle || !records.empty();
    portEXIT_CRITICAL(&lock);
    return busy;
}
TouchQueueStats touchQueueStats() {
    portENTER_CRITICAL(&lock);
    const TouchQueueStats stats{records.coalesced(), records.overflows()};
    portEXIT_CRITICAL(&lock);
    return stats;
}
void touchPublishGeneration() {
    const auto current = coreRuntimeGeneration();
    if (generation == current) // Only Core writes generation.
        return;
    portENTER_CRITICAL(&lock);
    generation = current;
    portEXIT_CRITICAL(&lock);
}
void touchMaintain() {
    const auto at = uint64_t(esp_timer_get_time() / 1000);
    const auto current = coreRuntimeGeneration();
    std::array<Raw, 16> batch{};
    size_t size{};
    bool lost{};
    portENTER_CRITICAL(&lock);
    generation = current;
    size = records.drain(batch, lost);
    portEXIT_CRITICAL(&lock);
    state.flush(current, at, post, nullptr);
    if (lost)
        state.sample(false, false, 0, 0, current, at, post, nullptr);
    for (size_t i = 0; i < size; ++i) {
        const auto &record = batch[i];
        // A single worker queues every old report before any current one. After flush(),
        // an old report can only continue a down already accepted by the new Launcher,
        // even if the last I2C read finishes after the first drain.
        if (record.generation != current && !state.delivered() &&
            (lost || !record.valid || !record.down ||
                !coreContinuesLauncherTouch(record.generation, record.at))) {
            // A stale idle (including the startup probe) only clears suppression.
            state.sample(record.valid && !record.down, false, 0, 0, current, at, post, nullptr);
            continue;
        }
        state.sample(
            record.valid, record.down, record.x, record.y, current, record.at, post, nullptr);
    }
}
void touchInterrupt() {} // IRQ is owned by the hardware worker.
uint64_t touchNextWake() {
    // Also cover runtime changes outside tick, including startup.
    return state.pending() || generation != coreRuntimeGeneration() ? 0 : UINT64_MAX;
}
