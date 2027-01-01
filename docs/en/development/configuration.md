[Русский оригинал](../../ru/development/configuration.md)

# Firmware configuration

The shared `config/sdkconfig.defaults` selects ESP32-S3, 16 MiB of QIO flash,
8 MiB of octal PSRAM at 80 MHz, binary native USB, authenticated NimBLE and LittleFS.
The `config/partitions.csv` layout uses the first 4 MiB of flash. It reserves two 1024 KiB
application slots, 192 KiB for protected factory packages and 1728 KiB for writable user storage.

A migration from the previous map moves `ota_1`, `factory` and `storage`. Before applying it to an existing device, back up and migrate user storage and provision the new factory image. Do not apply it as an application-only OTA update.

Hardware sources are under `src/modules/`. Device selection generates the board headers before component configuration. There is no C3 profile.

## Checking the Spark image for Wi-Fi driver code

Spark uses USB and BLE. On ESP32-S3 the hidden ESP-IDF 6.1 option
`CONFIG_ESP_WIFI_ENABLED=y` indicates SDK support for Wi-Fi. Forcing it to `n`
breaks the `esp_wifi_remote` build. Libraries listed on the linker command
line may contribute no code to the firmware.

After linking and before generating the `.bin`, the [Spark check](../../../tools/check_spark_wifi.py)
runs `CMAKE_NM` on the application ELF and driver archives. The build fails
if the ELF contains executable driver symbols, including startup, scanning,
connection and remote APIs, or the check cannot read the required symbols.
ROM addresses, data tables and shared BLE radio power functions do not indicate
that the Wi-Fi driver is present. This check covers the linked image.
It does not measure physical radio activity.

## BLE policy

`ble_enabled` is persisted separately from Companion and defaults to enabled. On Spark, re-enable Bluetooth in Settings or over USB. `CONFIG_FLINT_BLE_START_MEMORY_REQUIREMENT` reserves 64 KiB internal beyond the common reserve for startup. See [ARCHITECTURE.md](../architecture/ble-lifecycle.md) for lifecycle, worker, diagnostics and failures.

[Configuration layout and migration](repository-layout.md). Version: `config/version.cmake`; default ID: `config/devices.json`; generated files: `<build-dir>/generated/`.

## Device configuration

Python **3.11+** (standard-library `tomllib`) and Pillow are required. Each model
has one editable file: `config/devices/<model>/device.toml`. The display section comes from
the [Spark configuration](../../../config/devices/flint_spark/device.toml).

```toml
[modules.st7789]
rotation = 1
frequency = 40000000
pins = { mosi = 7, sclk = 6, cs = 5, dc = 4, reset = 8 }
```

An omitted module is disabled: its sources and ESP-IDF requirements are excluded
from firmware. Missing display/touch devices use minimal OS interface adapters.
Without a display, recovery reports its reason through the logger.

The same file contains `[modules.st7789.panel]`: glass and GRAM dimensions,
offsets, MADCTL, inversion, three-wire and the initialization sequence.
There are no separate panel files or preset references. `rotation`, `frequency`
and GPIO belong in `[modules.st7789]`. Landscape rotations 1 and 3, 240×280 glass, 240×320
GRAM and a 280×240 canvas are implemented; other geometries are rejected.
Matching dimensions do not establish matching electrical parameters or init commands.

The CST816 section in the same file defines the Spark wiring and touch transform.

```toml
[modules.cst816]
pins = { sda = 11, scl = 10, reset = 13, interrupt = 14 }
raw_size = [240, 280]
swap_xy = true
mirror_x = false
mirror_y = true
address = 0x15
frequency = 400000
```

Swapped raw dimensions must match the canvas. Verify mirroring and GPIO against
the physical board. Validation covers types, unknown fields, ESP32-S3 GPIO ranges,
duplicate GPIO assignments, dimensions, rotation, GRAM bounds and command lengths.
The selector rejects module assignments to GPIO19 (D−) and GPIO20 (D+), which
Companion uses for [USB Serial/JTAG on ESP32-S3](https://docs.espressif.com/projects/esp-idf/en/v6.1/esp32s3/api-guides/usb-serial-jtag-console.html#hardware-requirements).
Check the wiring, power supply and pins reserved for Flash and PSRAM on the physical board.

Canvas dimensions come from the supported panel geometry. Without a display,
the OS viewport remains 280×240; arbitrary canvas dimensions are not configurable.

Models are discovered automatically from `config/devices/<model>/device.toml`.
The directory name `flint_spark` identifies FlinT Spark. The file
`config/devices.json` stores only the default ID. If you have an older `sdkconfig`, use a
fresh build directory and a separate `sdkconfig`. Changing the ID alone will not update memory settings.

```sh
python3 tools/select_device.py --list
python3 tools/select_device.py --device flint_spark --build-dir build/spark --sdkconfig build/spark/sdkconfig --build
```

`src/modules/<id>/module.json` describes driver roles, sources and requirements;
it does not change when adding a board. New hardware types require a real driver,
a manifest and a configuration validator in the selector. A TOML section cannot
enable an unimplemented driver.

`device_config.h`, `device_display.h`, `device_touch.h` and `device.cmake` are
generated under `<build>/generated/board/`. The model's manual `device_config.h`,
`device.cmake`, `display.h` and `modules.json` are removed and no longer consumed.
CMake tracks TOML and manifests. Switching configurations removes stale headers
for disabled devices; invalid configurations leave previous generated files intact.
Protocol, Flash partitions and the pinned SDK are unchanged.

## Additional peripherals

Supported modules include `qmi8658`, `pcf85063`, `battery_adc`, `pwm_buzzer`,
`pwm_backlight`, `power_button`, and external `bmp280`, `bme280`, `veml7700`.
Sections, GPIO, native APIs, units and limitations are documented in the
[Spark guide](../hardware/spark.md) and module headers.
I2C sensors share SDA/SCL; address conflicts are rejected. BMP280 and BME280 can
coexist at different addresses.
