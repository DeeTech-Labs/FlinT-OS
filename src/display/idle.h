#pragma once
#include "display.h"
#include "input/touch.h"
#include <algorithm>
#include <iterator>

// Only instantiated for boards with a panel, a PWM backlight and a power button.
// All calls, including synchronous presentations, belong to the Core task.
namespace flint::firmware {
class DisplayIdle {
public:
    explicit DisplayIdle(bool (*reduceMotion)()) : reduceMotion_(reduceMotion) {}
    void settingsChanged() {
        motionKnown_ = false;
    }
    bool visible() const {
        return !off_ && !refresh_;
    }
    // Keep normal scheduling during a fade, a failed shutdown and a full-frame retry.
    DisplayState schedulingState() const {
        return off_ ? DisplayState::off : DisplayState::active;
    }
    TouchMode touchMode() const {
        if (off_)
            return TouchMode::wakeOnly;
        return refresh_ || displayInRecovery() ? TouchMode::blocked : TouchMode::active;
    }
    void doubleTap() {
        if (off_)
            wake_ = true;
    }
    uint64_t nextWake() const {
        return std::min(deadline_, faultOffAt_);
    }
    Error postInput(Core &core, const InputEvent &event) {
        const bool accepted = accepts(event);
        if (event.kind == InputKind::press && event.value == 1) {
            // An off-screen press is reserved for wake. For a visible card or
            // touch guard, suppress the whole click, including hold and release.
            const bool active = visible() && displayVisible() && !displayInRecovery();
            if (core.consumePowerButton(active ? DisplayState::active : DisplayState::off))
                return Error::cancelled;
        }
        return accepted ? core.postInput(event) : Error::cancelled;
    }
    // Returning false for a press tells ButtonState that no matching hold or
    // release may be posted, even if the runtime changes during wake.
    bool accepts(const InputEvent &event) {
        if (displayInRecovery()) {
            if (event.kind == InputKind::press && event.value == 1)
                wake_ = true;
            return event.kind == InputKind::touch_cancel;
        }
        if (!visible()) {
            if (event.kind == InputKind::press && event.value == 1)
                wake_ = true;
            // During repaint, finish a press already accepted by Core.
            // ButtonState never emits release for a wake-only press.
            return event.kind == InputKind::touch_cancel ||
                (refresh_ && event.kind == InputKind::release);
        }
        if (event.kind != InputKind::touch_cancel)
            activity_ = true;
        return true;
    }
    // Called after input, transports and Core::tick. A newly selected timeout
    // applies to the last physical interaction, not to a transport request.
    bool render(bool dirty, uint64_t now, unsigned seconds, bool canWake, bool busy, bool alert,
        Core *core = nullptr) {
        const bool prompt = alert && !alert_;
        activity_ |= alert != alert_;
        alert_ = alert;
        if (wake_ || prompt || (!canWake && off_)) {
            wake_ = false;
            activity_ = true;
            if (off_ && core)
                core->notifyDisplayWake();
            if (!visible())
                refresh(now);
            else if (displayInRecovery())
                dirty = true; // One explicit retry, even if the app is static.
        }
        if (off_)
            return false;
        if (cancelWake_) {
            // Recheck the live wake source and alert after the last failed frame.
            // An inhibited shutdown waits for a state change. A failed shutdown
            // requires a new wake request, never another automatic retry series.
            deadline_ = UINT64_MAX;
            if (canWake && !alert) {
                cancelWake_ = false;
                shutDown(core);
            }
            return false;
        }
        if (core && waitForBrightness(*core, now))
            return false;
        if (waitingForBrightness_) {
            waitingForBrightness_ = false;
            deadline_ = now;
        }
        const uint64_t interval = uint64_t(seconds) * 1000;
        recovery_ = displayInRecovery();
        const bool inhibit = !canWake || alert || recovery_;
        // Keep the original off boundary through PWM recovery, even when a
        // retry would otherwise run later. A manual wake starts a fresh cycle.
        if (faultOffAt_ != UINT64_MAX)
            faultOffAt_ = inhibit ? UINT64_MAX : after(last_, interval);
        if (refresh_ && (faultOffAt_ == UINT64_MAX || now < faultOffAt_))
            return deadline_ != UINT64_MAX && now >= deadline_;
        refresh_ = false;
        if (!started_ || activity_ || busy || inhibit || now < last_) {
            started_ = true;
            activity_ = false;
            last_ = now;
            faultOffAt_ = UINT64_MAX;
        }
        deadline_ = UINT64_MAX;
        const auto elapsed = now - last_;
        if (!inhibit && elapsed >= interval) {
            faultOffAt_ = UINT64_MAX;
            if (shutDown(core))
                return false;
            // A failed PWM stop or SPI command can leave either output uncertain.
            refresh(now);
            return true;
        }
        if (!displayVisible() && !recovery_) {
            // A brightness update can fail without invalidating the Core scene.
            if (core)
                core->notifyFrameFailed();
            refresh(now, inhibit ? UINT64_MAX : after(last_, interval));
            return true;
        }
        constexpr uint64_t DimLeadMs = 2000;
        const auto dimAfter = interval > DimLeadMs ? interval - DimLeadMs : 0;
        constexpr uint64_t StepMs = 40;
        static_assert((DisplayDimSteps - 1) * StepMs < DimLeadMs);
        const bool dim = !inhibit && elapsed >= dimAfter;
        // Do not repeat a failing dim level after restoring full brightness.
        if (dim && faultOffAt_ != UINT64_MAX)
            return dirty;
        unsigned step = 0;
        if (!dim) {
            faultOffAt_ = UINT64_MAX;
            motionKnown_ = reduced_ = false;
        } else if (elapsed - dimAfter >= (DisplayDimSteps - 1) * StepMs) {
            step = DisplayDimSteps;
        } else {
            // Snapshot once per fade. Never brighten an already reduced display
            // when motion is re-enabled midway through the dim interval.
            if (!motionKnown_) {
                reduced_ = reduced_ || reduceMotion_();
                motionKnown_ = true;
            }
            step = reduced_ ? DisplayDimSteps : 1 + unsigned((elapsed - dimAfter) / StepMs);
        }
        if (!displayDim(step)) {
            if (core)
                core->notifyFrameFailed();
            refresh(now, inhibit ? UINT64_MAX : after(last_, interval));
            return true;
        }
        if (!inhibit) {
            // Anchor all steps to input time. Skip missed and identical levels.
            const auto next = displayNextDimStep();
            auto delay = interval;
            if (next <= DisplayDimSteps)
                delay = std::min(interval, dimAfter + (next - 1) * StepMs);
            deadline_ = after(last_, delay);
        }
        return dirty;
    }
    // A synchronous presentation or scene fallback can close the flashlight
    // after the regular tick. Wait for Core's retry, not a separate frame timer.
    bool waitForBrightness(const Core &core, uint64_t now) {
        if (!core.brightnessRestorePending())
            return false;
        if (!refresh_)
            refresh(now);
        waitingForBrightness_ = true;
        deadline_ = faultOffAt_ = UINT64_MAX;
        return true;
    }
    // Re-arm only after the full frame, DISPON and PWM have all succeeded.
    void presented(uint64_t now, void (*cancelButtons)() = nullptr) {
        // Do not deliver a hold or release to the app behind Recovery, even
        // if the ordinary scene returns before the user releases the key.
        if (displayInRecovery() && cancelButtons)
            cancelButtons();
        // A failed scene transfer can still light a complete recovery frame.
        // During wake the normal scene must succeed, even on a static watchface.
        if (!displayVisible() || (refresh_ && displayInRecovery())) {
            if (!refresh_)
                refresh(now);
            constexpr unsigned delays[]{100, 500, 2000};
            if (attempts_ < std::size(delays))
                deadline_ = after(now, delays[attempts_++]);
            else {
                cancelWake_ = waking_ && !displayVisible();
                deadline_ = cancelWake_ ? now : UINT64_MAX;
            }
            return;
        }
        if (refresh_ || (recovery_ && !displayInRecovery())) {
            waking_ = refresh_ = activity_ = recovery_ = false;
            if (faultOffAt_ == UINT64_MAX)
                last_ = now;
            deadline_ = now; // Re-evaluate alerts, recovery and the current timeout once.
        }
    }

private:
    static uint64_t after(uint64_t at, uint64_t ms) {
        return ms < UINT64_MAX - at ? at + ms : UINT64_MAX;
    }
    bool shutDown(Core *core) {
        if (!displayOff()) {
            if (core)
                core->notifyFrameFailed();
            return false;
        }
        off_ = true;
        waking_ = refresh_ = false;
        if (core)
            core->notifyDisplayOff();
        return true;
    }
    void refresh(uint64_t now, uint64_t faultOffAt = UINT64_MAX) {
        faultOffAt_ = faultOffAt;
        waking_ |= off_;
        cancelWake_ = false;
        off_ = false;
        refresh_ = true;
        motionKnown_ = reduced_ = false;
        attempts_ = 0;
        deadline_ = now;
    }
    bool (*reduceMotion_)();
    bool reduced_{}, motionKnown_{}, waitingForBrightness_{};
    bool waking_{}, cancelWake_{};
    uint64_t last_{}, deadline_{UINT64_MAX}, faultOffAt_{UINT64_MAX};
    unsigned attempts_{};
    bool started_{}, off_{}, refresh_{}, wake_{}, alert_{}, activity_{}, recovery_{};
};
} // namespace flint::firmware
