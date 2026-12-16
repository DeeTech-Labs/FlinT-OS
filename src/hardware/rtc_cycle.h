#pragma once

#include "esp_err.h"
#include "rtc_time.h"

namespace flint::hardware {
struct RtcCycle {
    std::tm sample{};
    uint64_t sampledAt{}, next{};
    esp_err_t readStatus{ESP_ERR_INVALID_STATE}, writeStatus{ESP_ERR_INVALID_STATE};
    bool read{};
};

template <class Rtc, class Clock>
RtcCycle serviceRtc(
    Rtc &rtc, uint64_t at, uint64_t next, const std::tm *requested, Clock now) {
    constexpr uint64_t RefreshIntervalMs = 30000;
    RtcCycle result;
    if (requested) {
        result.writeStatus = rtc.set(*requested);
        if (result.writeStatus == ESP_OK)
            result.writeStatus = rtc.read(result.sample);
        if (result.writeStatus == ESP_OK) {
            const uint64_t actual = rtcToEpoch(result.sample), asked = rtcToEpoch(*requested);
            if (actual < asked || actual > asked + 1)
                result.writeStatus = ESP_ERR_INVALID_RESPONSE;
            else {
                result.readStatus = ESP_OK;
                result.sampledAt = now();
                result.next = result.sampledAt + RefreshIntervalMs;
                result.read = true;
                return result;
            }
        }
        // Failed writes do not certify a sample; probe the running clock independently.
        next = 0;
    }
    result.next = next;
    if (at >= next) {
        result.readStatus = rtc.read(result.sample);
        result.sampledAt = now();
        result.next = at + RefreshIntervalMs;
        result.read = true;
    }
    return result;
}
} // namespace flint::hardware
