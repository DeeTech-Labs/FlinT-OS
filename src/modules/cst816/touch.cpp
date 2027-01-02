#include "input/touch.h"
#include "board/device_config.h"
#include "board/device_touch.h"
#include "core/bridge.h"
#include "cst816.h"
#include "double_tap.h"
#include "esp_log.h"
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
enum class Acquisition : uint8_t { offline, idle, initializing, pending, reading };
Acquisition acquisition{};
bool ready{}, sampling{};
TouchMode mode = TouchMode::active;
flint::modules::DoubleTap doubleTap;
bool wakePending{};
uint32_t screenEpoch{};
uint64_t generation{}, nextRead{};
// Only the hardware worker schedules resets. A valid report replenishes the budget.
constexpr std::array<unsigned, 3> RetryDelayMs{1000, 2000, 4000};
uint64_t retryAt{UINT64_MAX};
unsigned retries{}, invalidSamples{};
portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
flint::Error post(void *, flint::InputEvent event) {
    return corePostInput(event);
}
void IRAM_ATTR wake(void *) {
    // Coalesce edges until the worker starts the next transfer, even across worker passes.
    portENTER_CRITICAL_ISR(&lock);
    const bool notify = mode != TouchMode::blocked && !wakePending &&
        acquisition != Acquisition::offline && acquisition != Acquisition::pending;
    if (notify)
        acquisition = Acquisition::pending;
    portEXIT_CRITICAL_ISR(&lock);
    if (notify)
        deviceHardwareWakeFromIsr();
}
void stopAndScheduleRetry(uint64_t at, esp_err_t error) {
    portENTER_CRITICAL(&lock);
    ready = false;
    doubleTap = {};
    wakePending = false;
    acquisition = Acquisition::offline;
    portEXIT_CRITICAL(&lock);
    controller.stop();
    sampling = false;
    if (retries < RetryDelayMs.size())
        retryAt = at + RetryDelayMs[retries++];
    else
        ESP_LOGE("cst816", "recovery exhausted: %s", esp_err_to_name(error));
}
bool start(uint64_t at) {
    retryAt = UINT64_MAX;
    // A null handle would tell the standalone driver to create a second bus.
    const auto bus = deviceI2cBus();
    const auto error = bus ? controller.beginAsync(FLINT_TOUCH_CONFIG, wake, nullptr, bus, at)
                           : ESP_ERR_INVALID_STATE;
    if (error != ESP_OK) {
        stopAndScheduleRetry(at, error);
        return false;
    }
    portENTER_CRITICAL(&lock);
    acquisition = Acquisition::initializing;
    portEXIT_CRITICAL(&lock);
    invalidSamples = 0;
    nextRead = 0;
    return true;
}
} // namespace
// Hardware-worker entry points never invoke Core or Lua.
bool touchWorkerBegin() {
    return start(uint64_t(esp_timer_get_time() / 1000));
}
void touchWorkerInterrupt() {
    if (controller.ready())
        sampling = true;
}
uint64_t touchWorkerNextWake() {
    if (retryAt != UINT64_MAX)
        return retryAt;
    return sampling ? nextRead : controller.nextInitWake();
}
void touchWorkerMaintain(uint64_t at) {
    if (retryAt != UINT64_MAX) {
        if (at >= retryAt)
            start(at);
        return;
    }
    if (controller.nextInitWake() != UINT64_MAX) {
        if (at < controller.nextInitWake())
            return;
        const auto error = controller.maintainInit(at);
        if (error != ESP_OK) {
            stopAndScheduleRetry(at, error);
            return;
        }
        if (!controller.ready())
            return;
        sampling = true;
    }
    if (!sampling || at < nextRead)
        return;
    portENTER_CRITICAL(&lock);
    if (mode == TouchMode::blocked || wakePending) {
        acquisition = Acquisition::idle;
        sampling = false;
        portEXIT_CRITICAL(&lock);
        return;
    }
    const auto epoch = screenEpoch;
    const bool detect = mode == TouchMode::wakeOnly;
    const auto acquisitionGeneration = generation;
    // An edge during the read may start a new contact just as this one ends.
    acquisition = Acquisition::reading;
    portEXIT_CRITICAL(&lock);
    flint::modules::TouchSample sample{};
    const auto error = controller.read(sample);
    int x = sample.x, y = sample.y;
    const bool hasPoint = sample.down || sample.releasePoint;
    const bool valid = error == ESP_OK && (!hasPoint || FLINT_TOUCH_TRANSFORM.map(x, y));
    portENTER_CRITICAL(&lock);
    const bool current = epoch == screenEpoch;
    const bool publish = current && mode == TouchMode::active;
    const bool wakeOnly = current && detect;
    const bool recognized = wakeOnly && doubleTap.sample(valid, sample.down, hasPoint, x, y, at);
    if (recognized)
        wakePending = true;
    const bool follow = publish ? sample.down : wakeOnly && doubleTap.tracking();
    if (publish)
        records.push({at, acquisitionGeneration, x, y, valid, sample.down, sample.releasePoint});
    if (valid)
        ready = true;
    if (acquisition == Acquisition::reading)
        acquisition = Acquisition::idle; // Preserve an IRQ received during the transfer.
    portEXIT_CRITICAL(&lock);
    if (valid)
        retries = 0;
    invalidSamples = valid ? 0 : invalidSamples + 1;
    if ((error != ESP_OK && error != ESP_ERR_INVALID_RESPONSE) || invalidSamples >= 3)
        stopAndScheduleRetry(at, error == ESP_OK ? ESP_ERR_INVALID_RESPONSE : error);
    else
        sampling = follow || (current && !valid);
    // Retain the earliest read time across idle IRQs without polling an idle controller.
    nextRead = at + 16;
    if (publish || recognized)
        coreWake(CoreWakeWork);
}
bool touchTakeDoubleTap() {
    portENTER_CRITICAL(&lock);
    const bool pending = wakePending;
    wakePending = false;
    portEXIT_CRITICAL(&lock);
    return pending;
}
void touchSetMode(TouchMode next) {
    portENTER_CRITICAL(&lock);
    if (mode == next) {
        portEXIT_CRITICAL(&lock);
        return;
    }
    mode = next;
    doubleTap = {};
    wakePending = false;
    ++screenEpoch;
    records.discard();
    if (acquisition == Acquisition::pending)
        acquisition = Acquisition::idle;
    portEXIT_CRITICAL(&lock);
    // One probe on entry also excludes fingers held across blanking or wake.
    if (next != TouchMode::blocked)
        deviceRequestTouchProbe();
    if (next != TouchMode::active) {
        state.sample(false, false, 0, 0, coreRuntimeGeneration(),
            uint64_t(esp_timer_get_time() / 1000), post, nullptr);
    }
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
    portENTER_CRITICAL(&lock);
    const auto phase = acquisition;
    const bool queued = !records.empty();
    portEXIT_CRITICAL(&lock);
    // A cancelled contact stays suppressed until release, even across reset. It must
    // not prevent idle work while the controller is offline.
    if (phase == Acquisition::offline)
        return queued || state.pending();
    return queued || phase != Acquisition::idle || state.busy();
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
        state.sample(record.valid, record.down, record.x, record.y, current, record.at, post,
            nullptr, record.releasePoint);
    }
}
void touchInterrupt() {} // IRQ is owned by the hardware worker.
uint64_t touchNextWake() {
    // Also cover runtime changes outside tick, including startup.
    return state.pending() || generation != coreRuntimeGeneration() ? 0 : UINT64_MAX;
}
