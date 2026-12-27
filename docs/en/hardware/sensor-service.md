# Hardware data service

Core exclusively owns the public sensors::Broker, permissions, subscriptions and cache.
The OS backend transports bounded desired snapshots and one latest sample per source
(up to16). Slow processing coalesces samples without memory growth. The worker never runs
Lua or reads Core state; it only notifies the owner task that transport data is available.

One conditional FreeRTOS worker owns all I2C, including touch/RTC, and battery ADC.
Without these configured modules its task and mailbox/cache are compiled out. The `flint_spark`
profile enables the CST816, QMI8658, PCF85063 and battery ADC.
The catalog comes from configuration; public sensor handles/chip ID checks start on demand.

CST816 reset uses 10 ms and 200 ms delays. Contact changes wake the worker via GPIO14
with a pull-up. Reads during contact are at least 16 ms apart, even with repeated
interrupts. The worker services touch between I2C transfers with a 5 ms timeout each.
Core drains up to 16 records per pass. Under pressure the queue merges intermediate
motion from the same contact. Overflow cancels the gesture. A finger held across an
application change must be released before starting a new gesture.

BMP/BME: forced12ms conversions then sleep, minimum1000ms/default5000ms; Bosch init uses
one transaction per worker turn. VEML7700: minimum500ms/default1000ms, gain1/8,100ms
integration,210ms deadline and shutdown after reads. Saturation fails; no autorange or
nonlinearity correction. IMU: minimum20ms/default40ms, CTRL2/CTRL3 ODR code7 below36ms,
code8 otherwise. Exact6DOF rate depends on QMI8658C revision. Acceleration is m/s2,+/-2g;
angular velocity rad/s,+/-512dps. Device axes are identity sensor X/Y/Z, never display-rotated.
Case/screen alignment and mounting calibration are physically unverified.

Without demand there is no public sensor polling; IMU powers down and ALS finishes its
current conversion then shuts down. Worker sleeps until IRQ, changed demand or a real
deadline. Failures stop drivers. Recovery increments source generation and publishes pending
to invalidate old good cache. Up to3 attempts before a valid sample use2/4s backoff; then
a new explicit refresh enables another cycle. Reading never renews sample timestamps.

Battery ADC uses a30s system cache. power keys: voltage_mv,age_ms,measured_at_ms,status;
failed or older-than90s voltage is unavailable. RTC UTC cache extrapolates from monotonic
time without Core-side I2C. One asynchronous pending write uses a token. Its verified readback
updates the UTC cache before completion is visible to Core. Oscillator-stop and malformed BCD fail.

PWM remains Core-owned. Beep limits:5s continuous,100ms between commands, quiet time at
least the previous burst, mute defaultfalse persisted by Core. Repeated commands cannot
extend a burst past5s. PWR/BOOT IRQs use30ms debounce and1000ms hold, focused input value1/2.
Power hold is asserted before task creation. Releasing power is explicit and requires
storage/transports quiesced; buttons never cut power themselves.

Diagnostics expose metadata, not raw permission-controlled readings: wakes/missed deadlines,
max wake/cycle times, stack watermark, gaps/coalescing and I2C/ADC counts/errors/durations.
These are runtime counters, not measured power. I2C counters cover I2cDevice transfers;
CST816 raw transfers use a separate driver.

## Build and migration

ESP-IDF6.1, ESP32-S3 and IgniteSDK ContractRevision0x20261115 are required. CMake checks
the contract revision in `platform/`. Rebuild packages for the incompatible revision. Partition layout and storage
formatting are unchanged; /storage/packages/settings.bin and grants.bin remain in place.
Existing grants never implicitly authorize new sensor permissions.

## Hardware validation still required

Host mocks and ESP32-S3 compile/build do not prove physical behavior. Check touch latency,
IRQ/overflow under I2C load; wiring/pullups/addresses; RTC oscillator-stop, battery removal,
readback/reboot; ADC calibration/divider; IMU ODR/axes/data readiness; disconnect/reconnect/
recovery; button bounce/hold and USB power. Record counters/stack, CPU awake time and
battery/USB current for idle/no-demand, ALS,20/40ms IMU and BLE. Test power loss during
settings/grants/RTC writes and safe shutdown. These timing, hardware and energy tests
have not been performed.

PWM deadline stop runs on the Core event loop: physical overrun under task contention needs device measurement; this is not a hardware cutoff timer.

## SDK revision

Normal builds use the `platform/` submodule. Only set an external `FLINT_PLATFORM_DIR` when developing the SDK.


## Background service VM model policy

The optional [background] device.toml section is independent of hardware selection. Spark
uses provisional max_services=2, total declared memory131072B and foreground reserve49152B.
This is an admission ceiling, not a physical two-VM guarantee. A missing section or
max_services=0 disables the API and Core allocates no service slots. There is no FreeRTOS
task per service: Core dispatches cooperative VMs sharing one Sensor Broker cache/cooldown
with explicit InstanceKey ownership.

The100ms window allows16384 instructions/64 native calls, quantum4096/16,4000us wall,
2000us callback and1000us native-call budgets. Minimum timer/sensor/flush periods are
100/100/60000ms. Configuration rejects unknown fields, invalid types/ranges and inconsistent
nested budgets. Wall counters use esp_timer; instruction counts are not wall-clock limits.

Admission checks current internal free heap and largest contiguous block after subtracting
CONFIG_FLINT_INTERNAL_MEMORY_RESERVE, foreground reserve and32768B of additional BLE startup
headroom. Existing VMs already consume free heap; the separate total policy bounds all
services' declared memory. PSRAM is not advertised as additional internal service memory.
Two live VMs still require validation under BLE/UI/Flash load.

When battery ADC is configured, low-energy policy reads fresh cached voltage_mv only.
The default3400mV threshold is configurable as background.low_voltage_mv. It is a conservative
voltage policy, not SOC percentage or remaining-runtime estimation. Failed/stale/unknown
voltage does not imply low energy. No battery module means no callback. Core owns energy
pause/resume and reasons.

The factory Services app shows actual service rows, three per page, state/reason and
state-dependent Start/Stop, Pause/Resume, Auto and Revoke controls. Actions execute only on
input release; target/action changes during a gesture cancel the command. Users can stop
a service and revoke execution locally without Flare. Core requires a verified installed
factory package and system.diagnostics; ordinary UI/service VMs cannot gain this privilege
from a package ID. The app requires CapBackground and is excluded on unsupported models.

Configuration tests and sandbox UI tests with mocked rows do not establish physical VM
behavior. Measure two-VM admission, peak/fragmented heap, Core wakeups, wall/CPU under BLE/UI
load and current for running/paused/no-services. Validate voltage thresholds with calibrated
battery input and power-cycle/autostart/grant revocation. Until the complete workload matrix is validated, max_services=2 remains provisional.

## Measuring footprint and resources

Use `idf.py -B build/<your-configuration> size` and the linker map from your own build.
Static DIRAM excludes Lua VMs, queues, caches and other runtime allocations. Measure
free/largest-block/peak heap and task watermarks under load; never reduce stacks or
reserves from one idle snapshot. Keep local logs/results in `temp/` and the task report,
outside validation documentation.
