#pragma once
#include <cstdint>

namespace flint::hardware {
enum class PowerSample { released, pressed, invalid };

// The caller sampled PWR before panel initialization. Only wait if it is still held.
// All times are monotonic milliseconds. No state survives this call.
inline bool confirmSafeStart(
    PowerSample initial, auto read, auto prompt, auto now, auto pause, auto hide) {
    using enum PowerSample;
    if (initial != pressed || read() != pressed || !prompt())
        return false;

    const auto start = now();
    auto changed = start;
    auto stable = pressed;
    auto raw = pressed;
    uint64_t pressAt{};
    bool releasedOnce = false;
    bool confirmed = false;
    for (;;) {
        const auto sample = read();
        const auto at = now();
        if (sample == invalid || at - start >= 5000)
            break;
        if (sample != raw) {
            changed = at;
            raw = sample;
        }
        if (raw != stable && at - changed >= 30) {
            stable = raw;
            if (!releasedOnce)
                releasedOnce = true;
            else if (stable == pressed)
                pressAt = changed;
            else {
                confirmed = changed - pressAt >= 80 && changed - pressAt <= 800;
                break;
            }
        }
        pause();
    }
    return hide() && confirmed;
}
} // namespace flint::hardware
