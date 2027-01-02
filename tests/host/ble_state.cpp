#include "ble/ble_link.h"
#include "ble/link_snapshot.h"
#include <cstdio>
#include <cstdlib>

int main() {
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
