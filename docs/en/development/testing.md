[Русский оригинал](../../ru/development/testing.md)

# Change validation

Use the SDK pinned in `platform/` with contract `0x20261115` and profile `flint_spark`. [Integration status](sdk-integration.md).


Run from the repository root in a configured C++/Python environment. OS host tests and the pinned SDK use separate build directories.

```sh
python3 -m pip install -r tools/requirements-docs.txt
python3 -m unittest discover -s tests/tooling -v
python3 tools/check_docs.py
cmake -S tests/host -B build/host -DCMAKE_BUILD_TYPE=Debug
cmake --build build/host --parallel 2 --config Debug
ctest --test-dir build/host --output-on-failure -C Debug
cmake -S platform -B platform/build/docs-sdk -DCMAKE_BUILD_TYPE=Debug
cmake --build platform/build/docs-sdk --parallel 2 --config Debug
ctest --test-dir platform/build/docs-sdk --output-on-failure -C Debug
```

Firmware: [build](../getting-started/building.md). Host tests do not validate physical USB/BLE, display, sleep, wakeup or Flash. Run `tools/test_lua_device.py` and `tools/check_install_responsiveness.py` separately; they modify test packages on the connected board.

## Checking flash headroom

CI runs this check after the firmware build. For a local check, pass the ESP-IDF build directory.

```sh
python3 -B tools/check_flash_headroom.py build
```

The tool verifies the checksum of `partition_table/partition-table.bin` and reads
each partition size. For each OTA slot it subtracts the complete length of
`flint_os.bin`, including headers, alignment and SHA-256. The warning starts at
10% remaining space to allow time to review the layout while roughly a tenth of
the slot remains for firmware growth. An exact fit passes with a warning.
Overflow in either slot, missing files or invalid checked formats return exit code 1.

The build pads `factory.bin` to the partition size. The tool checks its length
and LittleFS geometry, then counts blocks filled entirely with `0xff` bytes.
A share of 10% or less triggers a warning. This metric describes the image
contents. Actual available capacity depends on LittleFS block allocation and
metadata. The tool does not mount the filesystem.

## Spark IMU orientation

Use the pinned SDK in `platform/` and pySerial. Close other clients of the port and
stop other IMU measurements. Specify the Spark port and a new file. The second
command rechecks the saved data offline.

```sh
python tools/check_imu_poses.py capture --port /dev/ttyACM0 --output temp/imu.json
python tools/check_imu_poses.py analyze temp/imu.json
```

Look at the screen with its text upright. Mark the top before the screen turns off.
For each prompt, point the named side **toward the ceiling**, support the board
without pressing any buttons and press Enter. Keep it still until the next
prompt or result.

| Step | Facing up | Screen axis |
|---|---|---|
| 1 | RIGHT edge | +X |
| 2 | LEFT edge | −X |
| 3 | TOP edge | +Y |
| 4 | BOTTOM edge | −Y |
| 5 | SCREEN | +Z |
| 6 | BACK | −Z |

Each pose uses a separate session and a five-second lease for ten reads. The tool
stops the lease and closes the session before the next prompt. Restart from the
first pose after an error. The JSON contains the build identity and raw snapshots.
Both commands check all six poses. In `screen_from_sensor`, an entry of
`"X": "-Y"` means screen X equals the negative of sensor Y.

`consecutive_ms` and its median use device timestamps for consecutive IDs within
each pose. At least six such pairs are required. `skipped` counts gaps in the ID
sequence. These intervals measure sample publication. Companion allows one pull
every 200 ms. Hardware ODR cannot be inferred from these readings.

Units come from the SDK contract. The tool requires fresh samples under 200 ms old,
acceleration of 0.90–1.10 g (g = 9.80665 m/s²) and angular speed up to 0.12 rad/s.
Pose checks limit deviation from the mean, transverse mean acceleration and the
magnitude of the sum of opposite means to 0.05, 0.15 and 0.12 g respectively.
The tool checks three distinct axes and a right-handed frame. Consistently
mislabelled edges or movement between samples may escape detection. Repeat with
independently checked labels before using the result. Device settings stay intact.

## Testing 100 USB Companion sessions

Close Flare and serial monitors. Specify the Spark port and a new JSON path.
Use the pinned SDK in `platform/` and install pySerial.

```sh
python tools/check_usb_sessions.py --port /dev/ttyACM0 --output temp/usb-sessions.json
```

Keep the cable connected. Each software session opens the port, checks the
profile, contract and build through `hello` and `info`, reads diagnostics,
verifies the `session_close` reply and closes the port. Exit code 0 means
all 100 cycles completed. The first failure stops the run, saves the report
and returns 1.

The report records per-cycle and total durations, opens, acknowledgments and
completed cycles.
When `diagnostics_truncated=1`, absent counters are omitted.
At least one of `requests` and `loop_count` is required to check for a possible
reset. If both are missing the result is inconclusive. A decreasing counter
or rising error count stops the run. The `requests` count must advance by at
least four between samples. A reset followed by counter recovery between
samples can go undetected.

## Observing Spark for 72 hours

Connect Spark over USB, close Flare and serial monitors, and keep the host
awake. Use pySerial and the pinned SDK in `platform/`. Specify the port and
a new output path for each run. Check connectivity for one minute before
starting the full observation.

```sh
python3 tools/check_spark_endurance.py --port /dev/ttyACM0 --quick --output temp/spark-quick.jsonl
python3 tools/check_spark_endurance.py --port /dev/ttyACM0 --output temp/spark-72h.jsonl
```

Each sample opens a new session, checks `hello`, `info` and `diagnostics`,
verifies the `session_close` reply and closes the port before waiting.
The tool checks profile, build, contract and capabilities. A falling counter,
rising error or USB disconnect count, or insufficient growth in `requests` stops the run.
A reset between samples can escape detection if counters recover. Diagnostics
provide no dedicated restart counter.

`usb_disconnects` counts each confirmed transition to the disconnected state.
The tick hook records it after 20 ms of observed absence, even if the link
returns before the main task runs again. `usb_sof_glitches` counts brief
lapses in the start-of-frame (SOF) signal that clear before a disconnect
is confirmed. An increase alone does not imply a lost request. Closing
a session with `session_close` does not count as a physical disconnect.

Timing starts after the first successful session. On Linux the tool uses
`CLOCK_BOOTTIME` to include time spent in suspend. On systems without it,
the monotonic clock may pause during suspend. Keep the host awake. The full run
collects 865 samples at 300-second intervals. Quick mode collects 7 at
10-second intervals. A delay or interval overrun greater than 10% stops the
run without a catch-up sample. Exit code 0 means the selected mode completed.
Only a complete 72-hour run gives `observed_72h=true`.

With `--quick`, each sample includes `activity` alongside `memory`. It records
available display and BLE states, frame and logic counts, Lua memory use,
touch, worker and I²C statistics, and USB wakes. When `diagnostics_truncated=1`,
the firmware omitted some fields. A missing key means the value is unknown.
Measured zeros are explicit.

`core_wait_timeouts` counts waits by the main Core task that expired before
a notification arrived. It includes zero-tick checks when a deadline is
already due. Any successful notification, even with zero bits set, ends
the wait without increasing the counter. A watch face with a one-second
timer can increase this count while the screen is off. Use `usb_rx_wakes`
to track wakeups with a USB receive notification.

For a comparison, run the `--quick` command twice on the same firmware with
different output filenames. Keep the screen off for the first minute. In
the second run, press PWR once after the first sample and let the screen
time out. Compare `internal_free_bytes` and `internal_largest_bytes` at
`display_state=off`. Compare the increases in `display_frames` and
`hardware_worker_loops` over each run. A brief wake can fall between samples.

The tool writes each sample immediately as JSON Lines. The final `summary`
includes acknowledgments, gaps, duration and memory changes. Internal heap
and PSRAM fields cover free bytes, the largest free block and the minimum
since startup. Each field includes the sample count, first, last, minimum,
maximum and change from first to last. A change alone cannot establish a leak.

Truncated diagnostics omit missing fields. Continuing requires
`internal_free_bytes` and at least one of `requests` and `loop_count`.
`missing_errors` counts missing error and USB disconnect readings. Incomplete coverage sets
`error_coverage_complete=false`. A run without a summary is incomplete.

## Installation and rollback over USB

Close Flare and serial monitors. Start from a working watch face, with no other pending transfer.
Choose a new result filename and use the serial port for your board.

```sh
python tools/check_install_responsiveness.py --port /dev/ttyACM0 --output temp/install-report.json
```

The check reserves `test.flint.installcheck` and stops if that ID is already installed. It rejects
a damaged upload, retries from byte zero, interrupts verification, reconnects, resumes and
rolls back version 2 to version 1. During publication the Operations screen covers the counter.
It restores the prior application and removes its own package at the end. Check the JSON for
cleanup errors if the cable is disconnected during a run.

To confirm foreground Lua execution, the check needs at least two `logic_count` samples
with `install_active=1` before the `install_commit` reply. The count must increase
between the first and last samples. The pre-commit count is for reference only.
Too few samples or a decreasing count cause an `Inconclusive` error. An unchanged
count produces a separate failure. Both outcomes preserve the samples and the reason
in the JSON report. Insufficient data alone does not establish an application hang.
