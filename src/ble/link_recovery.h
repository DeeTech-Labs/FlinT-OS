#pragma once
#include "ble/link_snapshot.h"
#include <atomic>

namespace flint::ble {
// GAP and sync callbacks run on the host. The Core task may reverse an off request
// before the stop worker starts, even while a disconnect callback is returning.
class LinkRecovery {
    enum class Resume { none, deferred, queued };
    std::atomic<Resume> resume_{Resume::none};
    std::atomic<bool> incompleteRollback_{false};

public:
    enum class Action { none, clearStartFailure, queueAdvertising };

    // GATT setup failed before the host task started. A failed port deinit can leave
    // only part of the stack alive. Neither stop nor another init is safe until reboot.
    void finishGattRollback(
        int error, std::atomic<bool> &initialized, std::atomic<int> &lifecycleError) {
        if (!error) {
            initialized = false;
            return;
        }
        lifecycleError = error;
        incompleteRollback_ = true;
    }

    bool blocked() const {
        return incompleteRollback_.load();
    }

    bool beginAdvertising(bool enabled, bool stopping) {
        resume_ = !enabled && !stopping ? Resume::deferred : Resume::none;
        return enabled && !stopping;
    }

    bool deferred() const {
        return resume_.load() == Resume::deferred;
    }

    // Core owner only, after the worker has finished and before processing requests.
    Action reconcile(const LinkSnapshot &link) {
        if (!link.initialized && !link.desired)
            return Action::clearStartFailure;
        if (!link.desired || !link.initialized || link.stopRequested || link.lifecycleFailed ||
            link.hostReset || link.hasHandle)
            return Action::none;
        auto expected = Resume::deferred;
        return resume_.compare_exchange_strong(expected, Resume::queued) ? Action::queueAdvertising
                                                                         : Action::none;
    }

    bool takeQueued() {
        auto expected = Resume::queued;
        return resume_.compare_exchange_strong(expected, Resume::none);
    }

    void cancel() {
        resume_ = Resume::none;
    }
};
} // namespace flint::ble
