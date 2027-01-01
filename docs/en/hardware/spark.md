[Русский оригинал](../../ru/hardware/spark.md)

# FlinT Spark on ESP32-S3

The only profile, [`flint_spark`](../../../config/devices/flint_spark/device.toml),
targets the Waveshare ESP32-S3-Touch-LCD-1.69 with the model name printed on the board.
It enables every module in the table below.

## Build

Activate the ESP-IDF environment and run the commands from the FlinT-OS root.
If you have an older `sdkconfig`, use a fresh build directory and a separate
configuration file. With `tools/select_device.py`, pass
`--build-dir build/spark --sdkconfig build/spark/sdkconfig`.

```sh
cmake -S . -B build/spark -G Ninja -DIDF_TARGET=esp32s3 -DSDKCONFIG=build/spark/sdkconfig
cmake --build build/spark
```

The [shared defaults](../../../config/sdkconfig.defaults) target 16 MiB of QIO flash
and 8 MiB of octal PSRAM at 80 MHz. The standard [partition table](../../../config/partitions.csv)
uses the first 4 MiB of flash. If the device has a different layout, back up and
migrate its data before flashing. See [build and flash](../getting-started/building.md).

## Pin assignments

Inventory and the main pin assignment come from the [Waveshare guide](https://docs.waveshare.com/ESP32-S3-Touch-LCD-1.69)
and [official examples](https://github.com/waveshareteam/ESP32-S3-Touch-LCD-1.69).

For enclosure design, see the module's
[STEP model](../../../config/devices/flint_spark/mechanical/ESP32-S3-Touch-LCD-1_69.stp)
and [dimension drawing (PDF)](../../../config/devices/flint_spark/mechanical/ESP32-S3-Touch-LCD-1_69_size.pdf).
The manufacturer supplies the [original model archive](https://files.waveshare.com/wiki/ESP32-S3-Touch-LCD-1.69/ESP32-S3-Touch-LCD-1_69.zip)
and [drawing](https://files.waveshare.com/wiki/ESP32-S3-Touch-LCD-1.69/esp32-s3-touch-lcd-1_69_size.pdf).

| Peripheral | OS implementation | Pin assignments |
|---|---|---|
| ST7789V2, 240×280 | `flint::modules::St7789` | MOSI7, SCLK6, CS5, DC4, RST8 |
| CST816T | `flint::modules::Cst816` | I2C 0x15, RST13, INT14 |
| QMI8658C | `flint::modules::Qmi8658` | I2C 0x6b, INT38 |
| PCF85063A | `flint::modules::Pcf85063` | I2C 0x51, INT39 |
| Battery voltage | `flint::modules::BatteryAdc` | ADC1/GPIO1, 200k/100k divider, ×3 |
| Backlight | `flint::modules::PwmBacklight` | GPIO15, LEDC timer1/channel1 |
| Buzzer | `flint::modules::PwmBuzzer` | GPIO42, LEDC timer0/channel0 |
| Power/buttons | `flint::modules::PowerButton` | SYS_EN41, PWR40, BOOT0 |

The default CPU frequency is 240 MHz. The display uses four-wire SPI at 40 MHz, RGB565, inversion, `MADCTL=0x70` and rotation 1.
The 280×240 window starts at column 20 in GRAM. Touch coordinates map to
`(raw_y, 239 - raw_x)`. Native USB Serial/JTAG reserves GPIO19 (D−) and GPIO20 (D+).

The dimension drawing gives a landscape active area (`A.A`) of 32.63 × 27.97 mm.
The four rounded corners (`4×R5`) have a radius of about 43 pixels at 280×240.
The R7 dimension on the same drawing refers to the outer contour.
The [display driver](../architecture/display.md) handles a rectangular frame.
Keep text and icons inside the visible outline.

Touch/IMU/RTC share SDA11/SCL10 and one ESP-IDF bus. Drivers own only their device
handles; the common bus lasts until firmware restart. External pull-ups are
required and provided in the board schematic. Duplicate I2C addresses or other
functions assigned to these GPIO are rejected.

## Revisions and autonomous circuits

The [V2.1](https://files.waveshare.com/wiki/ESP32-S3-Touch-LCD-1.69/ESP32-S3-Touch-LCD-1.69_V2.1.pdf)
and [V2.2](https://files.waveshare.net/wiki/ESP32-S3-Touch-LCD-1.69/ESP32-S3-Touch-LCD-1.69_V2.pdf)
schematics assign the buzzer, RTC_INT, SYS_EN and SYS_OUT to GPIO42, 39, 41 and 40 respectively.
For the older board without a printed model name, [Waveshare](https://docs.waveshare.com/ESP32-S3-Touch-LCD-1.69/FAQ)
lists GPIO33, 41, 35 and 36 in the same order. Verify the board markings and schematic
before enabling these circuits. The firmware does not detect the revision automatically.
The schematics specify different values for R25 in the battery charging circuit — 82 kΩ
on V2.1 and 820 kΩ on V2.2.

The ETA6098 charges the battery autonomously and the ME6217 supplies 3.3 V.
The RST button connects to CHIP_PU.

For USB-only power, leave `CONFIG_FLINT_BATTERY_CONNECTED` off (the default).
On a board with a battery physically connected, enable **Battery connected to the
board's voltage divider** under **FlinT applications** and rebuild the firmware.
The firmware cannot detect battery presence automatically. It measures voltage
for [background service management](sensor-service.md). Charge percentage and
charging status are unavailable.

## Module usage

Every `src/modules/<id>/<id>.h` documents purpose, units, lifecycle, constraints
and an example. Drivers use `flint::modules`; common I2C/PWM and Bosch compensation
use `flint::hardware`. A section in the single device.toml selects a module;
unselected driver sources and IDF requirements are excluded.

Integration, units and limitations are documented in the [hardware data service](sensor-service.md). Old global deviceMotion/Environment/Light polling APIs are replaced by the Core Broker and bounded hardware worker.

## External BMP280, BME280 and VEML7700

These sensors are not onboard. Commented sections in `device.toml`
are examples to enable only after checking wiring, power and pull-ups. BMP280/BME280
use 0x76/0x77; VEML7700 uses 0x10. BMP280 and BME280 need different addresses if both
are connected.

Shared calibration and compensation follow the [Bosch BMP280 datasheet](https://www.bosch-sensortec.com/media/boschsensortec/downloads/datasheets/bst-bmp280-ds001.pdf)
and [BME280 datasheet](https://www.bosch-sensortec.com/media/boschsensortec/downloads/datasheets/bst-bme280-ds002.pdf).
The worker performs forced conversions on Broker demand; intervals, shutdown and diagnostics are documented in the [hardware data service](sensor-service.md). There is no permanent polling, altitude or sea-level correction.

## Physical validation

Check the board revision and GPIO, flash and PSRAM, backlight, display colors and
orientation, all four touch corners, RTC accuracy and IMU axis signs. Test battery
ADC, buzzer, buttons, power release and I2C/ADC failures separately. Measure idle
power. Builds and host tests cannot establish hardware behavior.
