#pragma once
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <algorithm>
#include <cstdint>

namespace flint::firmware {
struct CoreWaitResult {
    uint32_t reason;
    TickType_t waitTicks;
};
inline CoreWaitResult waitForCoreNotification(uint64_t at, uint64_t deadline, uint64_t &timeouts) {
    TickType_t waitTicks = portMAX_DELAY;
    if (deadline != UINT64_MAX) {
        const auto delay = deadline <= at ? 0 : deadline - at;
        const auto ticks = delay / portTICK_PERIOD_MS + (delay % portTICK_PERIOD_MS != 0);
        waitTicks = TickType_t(std::min<uint64_t>(ticks, portMAX_DELAY - 1));
    }
    uint32_t reason = 0;
    // A notification with no bits set still completes the wait successfully.
    if (xTaskNotifyWait(0, UINT32_MAX, &reason, waitTicks) == pdFALSE)
        ++timeouts;
    return {reason, waitTicks};
}
} // namespace flint::firmware
