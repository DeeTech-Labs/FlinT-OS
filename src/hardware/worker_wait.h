#pragma once
#include <algorithm>
#include <cstdint>

namespace flint::hardware {
// A finite wait is at least one tick and must not use the RTOS forever sentinel.
template <class Clock>
uint64_t workerWaitTicks(
    uint64_t deadline, uint64_t tickDurationMs, uint64_t waitForever, Clock now) {
    if (deadline == UINT64_MAX)
        return waitForever;
    // Preemption between two clock reads can turn a positive time left into an underflow.
    const auto at = now();
    const auto remaining = deadline > at ? deadline - at : 0;
    return std::min(remaining / tickDurationMs + 1, waitForever - 1);
}
} // namespace flint::hardware
