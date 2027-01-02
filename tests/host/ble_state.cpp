#include "ble/ble_link.h"
#include "ble/link_recovery.h"
#include <cstdio>
#include <cstdlib>
#include <source_location>

static void checkRecovery() {
    using Recovery = flint::ble::LinkRecovery;
    using enum Recovery::Action;
    Recovery recovery;
    flint::ble::LinkSnapshot link{
        .state = "connected", .desired = true, .initialized = true, .hasHandle = true};
    const auto check = [](bool result, std::source_location at = std::source_location::current()) {
        if (!result) {
            std::fprintf(stderr, "BLE recovery failed at line %u\n", unsigned(at.line()));
            std::exit(1);
        }
    };

    // Disable with an outstanding reply. GAP disconnects before USB cancels the stop.
    link.desired = false;
    link.hasHandle = false;
    check(!recovery.beginAdvertising(link.desired, false));
    check(recovery.reconcile(link) == none);
    link.desired = true;
    check(recovery.deferred());
    check(recovery.reconcile(link) == queueAdvertising);
    check(!recovery.deferred());
    check(recovery.reconcile(link) == none);
    check(recovery.takeQueued());
    check(recovery.beginAdvertising(link.desired, false));
    check(!recovery.takeQueued());
    link.state = "advertising";
    check(link.status() == flint::BleLinkState::advertising);
    check(recovery.reconcile(link) == none);
    link.state = "advertising_start_failed";
    check(recovery.reconcile(link) == none); // No retry loop on a real failure.

    // A later off request, reset, normal GAP restart or connection can supersede the event.
    check(!recovery.beginAdvertising(false, false));
    check(recovery.reconcile(link) == queueAdvertising);
    link.desired = false;
    check(recovery.takeQueued());
    check(!recovery.beginAdvertising(link.desired, false));
    check(recovery.reconcile(link) == none);
    link.desired = true;
    link.hostReset = true;
    check(recovery.reconcile(link) == none);
    recovery.cancel();
    link.hostReset = false;
    check(recovery.reconcile(link) == none);
    check(!recovery.beginAdvertising(false, false));
    link.hasHandle = true;
    check(recovery.reconcile(link) == none);
    link.hasHandle = false;
    check(recovery.reconcile(link) == queueAdvertising);
    check(recovery.beginAdvertising(true, false));
    check(!recovery.takeQueued());
    check(!recovery.beginAdvertising(true, true));
    check(recovery.reconcile(link) == none);

    check(!recovery.beginAdvertising(false, false));
    check(recovery.reconcile(link) == queueAdvertising);
    recovery.cancel(); // A stack transition or reset invalidates an already queued event.
    check(!recovery.takeQueued());
    check(recovery.reconcile(link) == none);

    // NimBLE port init succeeded but GATT failed before the host task was started.
    for (int result : {0, -1, 0x103}) {
        Recovery rollback;
        std::atomic<bool> initialized{true};
        std::atomic<int> lifecycleError{0};
        rollback.finishGattRollback(result, initialized, lifecycleError);
        check(lifecycleError == result);
        check(initialized == (result != 0));
        link = {.state = "gatt_failed",
            .initialized = initialized.load(),
            .lifecycleFailed = lifecycleError != 0};
        if (!result) {
            check(!rollback.blocked());
            check(rollback.reconcile(link) == clearStartFailure);
            continue;
        }
        // Neither a pending off request nor a later enable can recover a partial deinit.
        for (bool enabled : {false, true, false}) {
            link.desired = enabled;
            rollback.cancel();
            check(rollback.blocked());
            check(rollback.reconcile(link) == none);
            check(link.status() == flint::BleLinkState::error);
        }
    }

    // Completed start failures can have either a numeric error or just a diagnostic name.
    for (auto state : {"memory_failed", "worker_failed", "queue_failed", "nvs_failed",
             "initialization_failed", "gatt_failed"}) {
        link = {.state = state, .desired = true};
        link.lifecycleFailed = link.state == "memory_failed" || link.state == "worker_failed";
        check(recovery.reconcile(link) == none);
        link.desired = false;
        check(recovery.reconcile(link) == clearStartFailure);
    }
    for (auto state : {"stop_failed", "worker_failed", "deinitialization_failed"}) {
        link = {.state = state, .initialized = true, .lifecycleFailed = true};
        check(recovery.reconcile(link) == none);
        check(link.status() == flint::BleLinkState::error);
    }
}

int main() {
    checkRecovery();
    using enum flint::BleLinkState;
    flint::Platform platform;
    platform.ble_link_state = bleLinkSnapshot;
    if (platform.ble_link_state() != unavailable || bleLinkNextWake() != UINT64_MAX)
        return 1;

    flint::ble::LinkSnapshot link{.state = "disabled"};
    platform.ble_link_state = [&] { return link.status(); };
    const auto expect = [&](flint::BleLinkState expected) {
        if (platform.ble_link_state() != expected || platform.ble_link_state() != expected) {
            std::fprintf(stderr, "Unexpected BLE snapshot for %s, expected %d\n", link.state.data(),
                static_cast<int>(expected));
            std::exit(1);
        }
    };
    expect(off);
    link.desired = true;
    expect(starting);
    link.state = "starting";
    expect(starting);
    link.initialized = true;
    for (auto state : {"host_starting", "synced"}) {
        link.state = state;
        expect(starting);
    }
    link.state = "advertising";
    expect(advertising);
    link.hasHandle = true;
    link.state = "connected";
    expect(connected);
    link.hasHandle = false; // Disconnect before advertise() finishes.
    expect(starting);
    link.state = "advertising";
    expect(advertising);
    link.hasHandle = true;
    link.state = "connected";
    expect(connected);
    link.hostReset = true; // Reset without a preceding GAP disconnect.
    expect(error);
    link.state = "synced";
    link.hostReset = false;
    expect(starting);
    link.state = "advertising";
    expect(advertising); // A stale handle alone cannot prove a connection.
    link.state = "connected";
    link.desired = false; // An accepted settings reply can still be in flight.
    expect(stopping);
    link.state = "stopping";
    expect(stopping);
    link.stopRequested = true;
    link.state = "connected"; // A late GAP event during shutdown.
    link.desired = true;      // Policy reversal while the stop worker owns the stack.
    expect(stopping);
    link.lifecycleFailed = true;
    expect(error);
    link = {.state = "disabled"};
    expect(off);
    link.desired = true;
    for (auto state : {"nvs_failed", "queue_failed", "initialization_failed", "gatt_failed",
             "memory_failed", "worker_failed", "unexpected"}) {
        link.state = state;
        expect(error);
    }
    link.initialized = true;
    for (auto state : {"address_failed", "address_selection_failed", "advertisement_fields_failed",
             "scan_response_failed", "advertising_start_failed"}) {
        link.state = state;
        expect(error);
    }
    link.desired = false;
    link.lifecycleFailed = true;
    for (auto state : {"stop_failed", "deinitialization_failed", "worker_failed"}) {
        link.state = state;
        expect(error);
    }
}
