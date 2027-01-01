#pragma once
#include "board/device_config.h"
#include "sdkconfig.h"
#include <flint/app_api.h>

// A wired ADC input alone does not establish that a battery is installed.
#if FLINT_HAS_BATTERY && CONFIG_FLINT_BATTERY_CONNECTED
#define FLINT_BATTERY_ENABLED 1
#else
#define FLINT_BATTERY_ENABLED 0
#endif

namespace flint::hardware {
class BatteryPolicy {
public:
    explicit constexpr BatteryPolicy(unsigned thresholdMv) : thresholdMv_(thresholdMv) {}

    // Worker publishes a sample. Wake Core only if the energy decision may change.
    bool publish(bool success, int mv, uint64_t at) {
        failed_ = !success || mv <= 0;
        if (failed_)
            return false;
        voltageMv_ = unsigned(mv);
        measuredAt_ = at;
        return (voltageMv_ < thresholdMv_) != low_;
    }

    // Only Core changes the decision. An unknown reading preserves the last decision.
    bool lowEnergy(uint64_t at) {
        if (fresh(at))
            low_ = voltageMv_ < thresholdMv_;
        return low_;
    }

    Error read(std::string_view key, uint64_t at, AppReply &reply) const {
        if (key == "status")
            return reply.assign(failed_ ? "failed" : fresh(at) ? "valid" : "stale");
        if (key == "age_ms" || key == "measured_at_ms") {
            if (!voltageMv_ || at < measuredAt_)
                return Error::source_unavailable;
            reply.number = key == "age_ms" ? at - measuredAt_ : measuredAt_;
        } else if (key == "voltage_mv") {
            if (!fresh(at))
                return Error::source_unavailable;
            reply.number = voltageMv_;
        } else
            return Error::not_supported;
        reply.numeric = true;
        return Error::ok;
    }

private:
    bool fresh(uint64_t at) const {
        return !failed_ && at >= measuredAt_ && at - measuredAt_ <= 90000;
    }
    unsigned thresholdMv_, voltageMv_{};
    uint64_t measuredAt_{};
    bool failed_{true}, low_{};
};
} // namespace flint::hardware
