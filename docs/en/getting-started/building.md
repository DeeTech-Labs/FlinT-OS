# Building and flashing ESP32-S3

[Index](../README.md) · [Canonical Russian](../../ru/getting-started/building.md) · [Use/recovery](device-use.md)

Git, ESP-IDF6.1.0 (upstream tag v6.1), Python3.11+, Pillow in IDF managed Python are needed.
Install IDF using its platform installer/install script, activate export.ps1/export.sh and
check `idf.py --version`. Commands below start in OS root with matching esp32s3 toolchain.
Inspect git/submodule status first. The `platform/` submodule pins the SDK with contract `0x20261115`/FLM3.
If you have an older `sdkconfig`, use a fresh build directory and a separate `sdkconfig`. Passing only `--build-dir` does not isolate memory settings.

```sh
git submodule update --init --recursive
python -m pip install Pillow
python tools/select_device.py --list
python tools/select_device.py --device flint_spark --build-dir build/spark --sdkconfig build/spark/sdkconfig --build
```

List is read-only. Build selects device.toml, generates board/SDK assets under its build
tree and runs IDF; the sdkconfig is isolated. Activated-IDF alternative:

```sh
idf.py -B build/spark -DSDKCONFIG=build/spark/sdkconfig -DIDF_TARGET=esp32s3 -DFLINT_DEVICE=flint_spark build size
```

Success: Project build complete, flint_os.bin/factory.bin and app slot size check. Clear an
old sibling override with explicit FLINT_PLATFORM_DIR=<OS checkout>/platform. set-target is
for intentional target changes, not every build. If the remote lacks a locally coordinated
pin, obtain the owning SDK checkout/bundle from maintainers; never substitute latest. With
provided local SDK use `git -c submodule.platform.url=<SDK path> submodule update --init platform`.
No claim is made that local commits were published.

## Flash explicitly

Verify the [Spark revision and GPIO](../hardware/spark.md)
and check for 16 MiB of QIO flash and 8 MiB of octal PSRAM at 80 MHz. Back up important
data. If the layout differs, [migrate your data](../development/configuration.md) first.
This command **writes the firmware, partition table and factory image**.

```sh
python tools/select_device.py --device flint_spark --build-dir build/spark --sdkconfig build/spark/sdkconfig --build --flash --port COM7
```

Use your actual port (/dev/ttyACM0 on Linux); do not run without your board/update plan.
Flare has no firmware updater. App-only OTA does not update factory/partitions; firmware
and factory.bin need the same SDK. The layout uses the first 4 MiB of flash and includes two
1 MiB application slots, 192 KiB for `factory`, 1728 KiB for `storage` and service partitions.

Factory is read-only. User storage is scanned only after a mount fails, and automatic formatting
requires an entirely erased, readable partition. Unreadable or nonempty corrupted storage is not
autoformatted and leads to recovery. USB carries binary
Companion, not logs: close monitors before Flare. BOOT/reset follows actual board wiring.
External BMP280, BME280
and VEML7700 sensors are disabled. The main task uses a 32 KiB internal stack. Lua C-call nesting is limited to 40.
Builds do not measure heap/watermark/power/latency. Core executes UI/services, hardware worker
only hardware. [Acceptance](../hardware/sensor-service.md), [host checks](../development/testing.md).
Explicit physical smoke after creating temp/: `python tools/test_lua_device.py --port COM7
--report temp/spark-lua.json`. It changes test.lua-* packages/active application, not firmware;
it is separate from normal CTest. Other OS/IDF versions need their own validation.

After a script fault, the test checks the saved clock package and component. A Lua watch face must have a live VM within 32 KiB. A declarative face must release Lua memory. On completion the test restores the original foreground app and verifies the saved clock selection.
