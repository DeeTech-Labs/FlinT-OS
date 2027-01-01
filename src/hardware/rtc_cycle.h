#pragma once

#include "esp_err.h"
#include "rtc_time.h"
#include <cstdint>
#include <iterator>

namespace flint::hardware {
// Match Core's minimum trusted UTC, even for syntactically valid calendar data.
inline constexpr uint64_t MinRtcEpoch = 1700000000;

struct RtcCycle {
    uint64_t epoch{}, sampledAt{};
    esp_err_t readStatus{ESP_ERR_INVALID_STATE}, writeStatus{ESP_ERR_INVALID_STATE};
    bool read{};
};

// Worker-owned. A failed attempt never delays an explicit synchronization.
struct RtcSchedule {
    uint64_t next{};
    unsigned retries{};

    void finish(uint64_t at, esp_err_t status) {
        constexpr unsigned delays[]{100, 500, 2000};
        if (status == ESP_OK)
            retries = 0;
        const auto delay =
            status != ESP_OK && retries < std::size(delays) ? delays[retries++] : 30000;
        next = at + delay;
    }
};

// Access under mailboxLock. The return value requests one Core wake after publication.
class RtcCache {
public:
    bool beginWrite() {
        if (sync_ == Sync::writing)
            return false;
        sync_ = Sync::writing;
        epoch_ = 0;
        return true;
    }

    bool publish(const RtcCycle &cycle, bool requested) {
        // A sync may have arrived while the worker was reading the previous time.
        if (!cycle.read || (!requested && sync_ != Sync::idle))
            return false;
        const bool wake = requested || (!epoch_ && cycle.epoch);
        // After a failed sync periodic reads may still return the old clock.
        sync_ = requested && cycle.writeStatus != ESP_OK ? Sync::failed : Sync::idle;
        epoch_ = sync_ == Sync::failed ? 0 : cycle.epoch;
        sampledAt_ = cycle.sampledAt;
        return wake;
    }

    bool read(uint64_t at, uint64_t &epoch) const {
        if (!epoch_ || at < sampledAt_)
            return false;
        epoch = epoch_ + (at - sampledAt_) / 1000;
        return true;
    }

private:
    uint64_t epoch_{}, sampledAt_{};
    enum class Sync { idle, writing, failed } sync_{};
};

template <class Rtc, class Clock, class Begin>
RtcCycle serviceRtc(Rtc &rtc, uint64_t at, RtcSchedule &schedule, const std::tm *requested,
    Clock now, Begin begin) {
    RtcCycle result;
    if (!requested && at < schedule.next)
        return result;
    result.read = true;
    std::tm sample{};
    const auto ready = rtc.ready() ? ESP_OK : begin();
    if (requested) {
        result.writeStatus = ready == ESP_OK ? rtc.set(*requested) : ready;
        if (result.writeStatus == ESP_OK)
            result.writeStatus = rtc.read(sample);
        if (result.writeStatus == ESP_OK) {
            const uint64_t actual = rtcToEpoch(sample), asked = rtcToEpoch(*requested);
            if (actual < asked || actual > asked + 1)
                result.writeStatus = ESP_ERR_INVALID_RESPONSE;
        }
    }
    // A failed write requires an independent read. Only a verified write confirms sync.
    result.readStatus = ready;
    if (ready == ESP_OK && (!requested || result.writeStatus != ESP_OK))
        result.readStatus = rtc.read(sample);
    result.sampledAt = now();
    if (result.readStatus == ESP_OK) {
        const auto epoch = rtcToEpoch(sample);
        if (epoch >= MinRtcEpoch)
            result.epoch = epoch;
        else
            result.readStatus = ESP_ERR_INVALID_RESPONSE;
    }
    schedule.finish(result.sampledAt, result.readStatus);
    return result;
}
} // namespace flint::hardware
