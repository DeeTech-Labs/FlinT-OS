#pragma once
#include <flint/core.h>
#include <string_view>

namespace flint::ble {
// Read on the Core owner task. Neither a policy change nor a remembered peer proves a GAP link.
struct LinkSnapshot {
    bool hostReset{};
    std::string_view state;
    bool desired{};
    bool initialized{};
    bool stopRequested{};
    bool lifecycleFailed{};
    bool hasHandle{};

    BleLinkState status() const {
        using enum BleLinkState;
        if (lifecycleFailed)
            return error;
        if (state == "disabled")
            return desired ? starting : off;
        if (stopRequested || state == "stopping" || (!desired && initialized))
            return stopping;
        if (hostReset)
            return error;
        if (state == "starting" || state == "host_starting" || state == "synced")
            return starting;
        if (initialized && desired) {
            if (state == "connected")
                return hasHandle ? connected : starting;
            if (state == "advertising")
                return advertising;
        }
        // Includes startup/advertising failures and any unrecognized diagnostic state.
        return error;
    }
};
} // namespace flint::ble
