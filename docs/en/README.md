<p align="center">
  <img src="../../resources/docs/flint-os-board.svg" alt="FlinT OS: amber Spark schematic with Ignite, Core and ESP32-S3 layers" width="1200">
</p>

<p align="center">
  <a href="https://github.com/DeeTech-Labs/FlinT-OS/actions/workflows/host-tests.yml"><img src="https://github.com/DeeTech-Labs/FlinT-OS/actions/workflows/host-tests.yml/badge.svg?branch=main" alt="Platform and S3 CI status" height="30"></a>
  <a href="hardware/spark.md"><img src="../../resources/docs/badges/spark.svg" alt="Spark board profile for ESP32-S3" height="30"></a>
  <a href="#documentation-index"><img src="../../resources/docs/badges/docs.svg" alt="FlinT OS documentation index" height="30"></a>
  <a href="../../LICENSE"><img src="../../resources/docs/badges/license.svg" alt="PolyForm Noncommercial 1.0.0 license" height="30"></a>
</p>

# FlinT OS

Firmware for **FlinT Spark** on ESP32-S3: install watch faces, apps, and themes without reflashing.

**Status: alpha.**

[Build](#quick-start) · [Flash](#flashing) · [Develop](#project-layout-and-testing) · [Русский](../../README.md)

## What it is

- **Ignite.** Install apps, watch faces, themes and languages as separate packages. App code runs in a bounded Lua runtime.
- **Flare.** Manage packages and permissions from your computer over USB or authenticated BLE.
- **Recovery.** Recovery does not depend on the running app. Factory packages are read-only; user packages and settings are stored separately.

## Quick start

You need Git, an activated **ESP-IDF 6.1.0** environment, and Python **3.11+**. Run these commands from the repository root:

```sh
git submodule update --init --recursive
python -m pip install Pillow
python tools/select_device.py --device flint_spark --build-dir build/spark --sdkconfig build/spark/sdkconfig --build
```

This only builds: no board is required. It produces `flint_os.bin` and `factory.bin`, using the pinned [IgniteSDK](https://github.com/DeeTech-Labs/Flint-IgniteSDK/blob/746ad0a7dfe14c1a8e51fc261bd6b49ecd6a3ab7/README.md) in `platform/`. See the [build guide](getting-started/building.md) for ESP-IDF setup, isolated builds and direct `idf.py` commands.

## Flashing

Before writing firmware, verify the [board revision and pin assignments](hardware/spark.md). Back up important data and migrate it before flashing if the partition layout differs. First-time provisioning writes the firmware, partition table and factory image. An application-only OTA update does not replace it. [Flashing commands](getting-started/building.md) · [Connect with Flare and recover a device](getting-started/device-use.md).

## Application controls

Use **Ignite Hub** in [Flint Flare](https://github.com/DeeTech-Labs/Flint-Flare) to install, launch and remove user packages, select the watch face, theme and language, and grant or revoke permissions. [Ignite package format and build guide](development/ignite-packages.md).

## Spark hardware

The `flint_spark` profile targets the **ESP32-S3** with a 240×280 ST7789V2 display and a 280×240 UI. It enables touch input, backlight, IMU, RTC, buzzer, power control and buttons. Battery voltage monitoring defaults to off. Spark uses 16 MiB of QIO flash and 8 MiB of octal PSRAM at 80 MHz. To connect, update Flare to a build that supports `flint_spark`. [Pinout](hardware/spark.md) · [Flash layout and migration](development/configuration.md).

## Project layout and testing

`src/` contains drivers, transport and recovery; `config/` defines boards and partitions; `platform/` contains the shared Core and Runtime. [Repository layout](development/repository-layout.md) · [SDK integration](development/sdk-integration.md).

[Platform and S3 CI](https://github.com/DeeTech-Labs/FlinT-OS/actions/workflows/host-tests.yml) runs host tests and builds the ESP32-S3 firmware. It does not test a physical device. [Local tests](development/testing.md) · [Sensor and background-service validation](hardware/sensor-service.md).

## Documentation

- **Getting started:** [documentation index](#documentation-index), [build and flash](getting-started/building.md), [use and recovery](getting-started/device-use.md).
- **Development:** [architecture](architecture/overview.md), [Companion USB/BLE](architecture/companion-protocol.md), [add a module](development/extending.md), [tools](development/tools.md).
- **Project:** [roadmap](project/roadmap.md) and [changelog](../../CHANGELOG.md).

[FlinT website](https://flint.deetech.ru/) · [Ecosystem documentation](https://github.com/DeeTech-Labs/Flint-IgniteSDK/blob/746ad0a7dfe14c1a8e51fc261bd6b49ecd6a3ab7/docs/en/README.md) · [Website source](https://github.com/DeeTech-Labs/FlinT-Web)

## Contributing

[Contributing guide](development/contributing.md) · [Support](project/support.md) · [Security](project/security.md) · [Code of conduct](project/code-of-conduct.md) · [Discussions](https://github.com/DeeTech-Labs/FlinT-OS/discussions)

## License

[PolyForm Noncommercial 1.0.0](../../LICENSE) + [FlinT Community Exception](legal/community-exception.md). [Licensing terms](legal/licensing.md) · [Component notices](../../NOTICE).

## Contributors

FlinT OS is developed by [DeeTech Labs](https://github.com/DeeTech-Labs) and the [project contributors](https://github.com/DeeTech-Labs/FlinT-OS/graphs/contributors). Thanks for the code, tests, bug reports, docs and translations.

## Documentation index

### Getting started

- [Build and flash](getting-started/building.md).

### Architecture

- [Overview](architecture/overview.md).
- [Display / recovery](architecture/display.md).
- [BLE lifecycle](architecture/ble-lifecycle.md).
- [Input / system UI](architecture/input-and-system-ui.md).
- [Companion](architecture/companion-protocol.md).

### Hardware

- [FlinT Spark](hardware/spark.md).

### Development

- [Layout and migration](development/repository-layout.md).
- [Configuration](development/configuration.md).
- [Tools](development/tools.md).
- [Ignite packages](development/ignite-packages.md).
- [Testing](development/testing.md).
- [SDK integration status](development/sdk-integration.md).

### Validation

- [Diagnostics and measurements](development/testing.md).

### Project

- [Roadmap](project/roadmap.md).
- [Changelog](../../CHANGELOG.md).
- [Contributing](development/contributing.md).
- [Security](project/security.md).
- [Support](project/support.md).
- [Code of conduct](project/code-of-conduct.md).

### Licensing

- [commercial-license](legal/commercial-license.md).
- [community-exception](legal/community-exception.md).
- [hardware-license](legal/hardware-license.md).
- [licensing](legal/licensing.md).
- [sdk-development-permission](legal/sdk-development-permission.md).
- [trademarks](legal/trademarks.md).
