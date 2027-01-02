#pragma once

#include <cstdint>
#include <cstdlib>

namespace flint::modules {
// Only the hardware worker samples contacts. Mode changes reset the recognizer
// under the same lock. Waiting for a second tap needs no timer.
class DoubleTap {
public:
    bool tracking() const {
        return phase_ == Phase::first || phase_ == Phase::second;
    }

    bool sample(bool valid, bool down, bool hasPoint, int x, int y, uint64_t at) {
        if (!valid) {
            phase_ = Phase::blocked;
            return false;
        }
        if (tracking()) {
            // A delayed read can hide motion or a release. Reject uncertain pairs.
            if (at - last_ > 48 || at - start_ > 192 || (hasPoint && distance(x, y) > 8)) {
                phase_ = down ? Phase::blocked : Phase::idle;
                return false;
            }
            last_ = at;
            if (down)
                return false;
            const bool tap = at - start_ >= 32;
            const bool wake = tap && phase_ == Phase::second;
            phase_ = tap && !wake ? Phase::gap : Phase::idle;
            return wake;
        }
        if (!down) {
            if (phase_ == Phase::blocked)
                phase_ = Phase::idle;
            return false;
        }
        if (phase_ == Phase::blocked)
            return false;
        const auto gap = at - last_;
        if (phase_ == Phase::gap && gap < 48) {
            phase_ = Phase::blocked;
            return false;
        }
        phase_ = phase_ == Phase::gap && gap <= 320 && distance(x, y) <= 24 ? Phase::second
                                                                            : Phase::first;
        x_ = x;
        y_ = y;
        start_ = last_ = at;
        return false;
    }

private:
    enum class Phase { blocked, idle, first, gap, second };
    Phase phase_{Phase::blocked}; // Require a fresh no-contact report after entry or reset.
    uint64_t start_{}, last_{};
    int x_{}, y_{};
    int distance(int x, int y) const {
        return std::abs(x - x_) + std::abs(y - y_);
    }
};
} // namespace flint::modules
