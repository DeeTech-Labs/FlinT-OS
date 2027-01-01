#include "hardware/battery_policy.h"
#include "hardware/peripherals.h"
#include <cstdio>
#include <cstdlib>

#define CHECK(x)                                                                                   \
    do {                                                                                           \
        if (!(x)) {                                                                                \
            std::fprintf(stderr, "line %d: %s\n", __LINE__, #x);                                   \
            std::abort();                                                                          \
        }                                                                                          \
    } while (false)

int main() {
    using namespace flint;
    static_assert(FLINT_HAS_BATTERY && !FLINT_BATTERY_ENABLED);
    deviceHardwareBegin();
    AppReply reply;
    for (const auto key : {"status", "voltage_mv", "age_ms", "measured_at_ms"})
        CHECK(devicePowerStatus(key, reply) == Error::not_supported);
    CHECK(!deviceBackgroundLowEnergy());
    Values diagnostics;
    deviceHardwareDiagnostics(diagnostics);
    CHECK(diagnostics.at("hardware_worker_ready") == "0");

    hardware::BatteryPolicy battery(3400);
    const auto status = [&](uint64_t at) {
        CHECK(battery.read("status", at, reply) == Error::ok && !reply.numeric);
        return std::string_view(reply.text.data(), reply.size);
    };
    CHECK(!battery.lowEnergy(0));
    CHECK(battery.read("voltage_mv", 0, reply) == Error::source_unavailable);
    CHECK(battery.read("age_ms", 0, reply) == Error::source_unavailable);
    CHECK(!battery.publish(false, 3300, 0));
    CHECK(!battery.lowEnergy(0));
    CHECK(!battery.publish(true, 3500, 100));
    CHECK(status(100) == "valid" && !battery.lowEnergy(100));
    CHECK(battery.publish(true, 3399, 30100));
    CHECK(battery.lowEnergy(30100));
    CHECK(!battery.publish(true, 3350, 60100));
    CHECK(battery.read("voltage_mv", 150100, reply) == Error::ok);
    CHECK(reply.numeric && reply.number == 3350);
    CHECK(status(150101) == "stale" && battery.lowEnergy(150101));
    CHECK(battery.read("voltage_mv", 150101, reply) == Error::source_unavailable);
    CHECK(!battery.publish(false, 4000, 160000));
    CHECK(status(160000) == "failed" && battery.lowEnergy(160000));
    CHECK(!battery.publish(true, 0, 190000));
    CHECK(battery.lowEnergy(190000));
    CHECK(battery.read("voltage_mv", 190000, reply) == Error::source_unavailable);
    CHECK(battery.read("measured_at_ms", 190000, reply) == Error::ok && reply.number == 60100);
    CHECK(battery.read("age_ms", 190000, reply) == Error::ok && reply.number == 129900);

    // If Core was too busy to observe a recovery before it expired, keep the pause.
    CHECK(battery.publish(true, 3600, 220000));
    CHECK(battery.lowEnergy(310001));
    CHECK(battery.publish(true, 3400, 320000));
    CHECK(!battery.lowEnergy(320000));
    CHECK(!battery.publish(false, 3300, 350000));
    CHECK(!battery.lowEnergy(350000));
}
