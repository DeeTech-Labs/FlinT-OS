#pragma once
#include "display.h"
#include <iterator>

// Only instantiated for boards with a panel, a PWM backlight and a power button.
// All calls, including synchronous presentations, belong to the Core task.
namespace flint::firmware {
class DisplayIdle {
public:
    bool visible() const {
        return !off_ && !refresh_;
    }
    uint64_t nextWake() const {
        return deadline_;
    }
    // Returning false for a press tells ButtonState that no matching hold or
    // release may be posted, even if the runtime changes during wake.
    bool accepts(const InputEvent &event) {
        if (!visible()) {
            if (event.kind == InputKind::press && event.value == 1)
                wake_ = true;
            return event.kind == InputKind::touch_cancel;
        }
        if (event.kind != InputKind::touch_cancel)
            activity_ = true;
        return true;
    }
    // Called after input, transports and Core::tick. A newly selected timeout
    // applies to the last physical interaction, not to a transport request.
    bool render(bool dirty, uint64_t now, unsigned seconds, bool canWake, bool busy, bool pairing) {
        const bool prompt = pairing && !pairing_;
        activity_ |= pairing != pairing_;
        pairing_ = pairing;
        if (wake_ || prompt || (!canWake && off_)) {
            wake_ = false;
            activity_ = true;
            if (!visible())
                refresh(now);
        }
        if (off_)
            return false;
        if (refresh_)
            return deadline_ != UINT64_MAX && now >= deadline_;

        recovery_ = displayInRecovery();
        if (!displayVisible() && !recovery_) {
            // A brightness update can fail without invalidating the Core scene.
            refresh(now);
            return true;
        }
        const bool inhibit = !canWake || pairing || recovery_;
        if (!started_ || activity_ || busy || inhibit || now < last_) {
            started_ = true;
            activity_ = false;
            last_ = now;
        }
        deadline_ = UINT64_MAX;
        const uint64_t interval = uint64_t(seconds) * 1000;
        const auto elapsed = now - last_;
        if (!inhibit && elapsed >= interval) {
            if (displayOff()) {
                off_ = true;
                return false;
            }
            // A failed PWM stop or SPI command can leave either output uncertain.
            refresh(now);
            return true;
        }
        constexpr uint64_t DimLeadMs = 2000;
        const auto dimAfter = interval > DimLeadMs ? interval - DimLeadMs : 0;
        const bool dim = !inhibit && elapsed >= dimAfter;
        if (!displayDim(dim)) {
            refresh(now);
            return true;
        }
        if (!inhibit)
            deadline_ = after(last_, dim ? interval : dimAfter);
        return dirty;
    }
    // Re-arm only after the full frame, DISPON and PWM have all succeeded.
    void presented(uint64_t now) {
        // A failed scene transfer can still light a complete recovery frame.
        // During wake the normal scene must succeed, even on a static watchface.
        if (!displayVisible() || (refresh_ && displayInRecovery())) {
            if (!refresh_)
                refresh(now);
            constexpr unsigned delays[]{100, 500, 2000};
            deadline_ =
                attempts_ < std::size(delays) ? after(now, delays[attempts_++]) : UINT64_MAX;
            return;
        }
        if (refresh_ || (recovery_ && !displayInRecovery())) {
            refresh_ = activity_ = recovery_ = false;
            last_ = now;
            deadline_ = now; // Re-evaluate pairing, recovery and the current timeout once.
        }
    }

private:
    static uint64_t after(uint64_t at, uint64_t ms) {
        return ms < UINT64_MAX - at ? at + ms : UINT64_MAX;
    }
    void refresh(uint64_t now) {
        off_ = false;
        refresh_ = true;
        attempts_ = 0;
        deadline_ = now;
    }
    uint64_t last_{}, deadline_{UINT64_MAX};
    unsigned attempts_{};
    bool started_{}, off_{}, refresh_{}, wake_{}, pairing_{}, activity_{}, recovery_{};
};
} // namespace flint::firmware
