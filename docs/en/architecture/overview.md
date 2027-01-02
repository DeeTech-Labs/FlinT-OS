[Русский оригинал](../../ru/architecture/overview.md)

# FlinT OS architecture

`main/app_main.cpp` initializes NVS and starts the application loop. `src/core/application.cpp` owns Core and integrates hardware adapters with the portable SDK. USB, BLE and input dispatch work to the Core owner. OS owns hardware implementations; pinned `platform/` owns shared contracts.

- [Display and recovery](display.md).
- [BLE lifecycle](ble-lifecycle.md).
- [Input and system UI](input-and-system-ui.md).
- [Companion](companion-protocol.md).
- [Repository layout](../development/repository-layout.md).
- [Diagnostics](../development/testing.md).
- [IgniteSDK](https://github.com/DeeTech-Labs/Flint-IgniteSDK/blob/4aa499d0750a4b9b64526b7813017fd0257bfec1/docs/en/ARCHITECTURE.md).

Settings belong in `config/`, hardware module implementations in `src/modules/`. Selected headers, version and factory packages are generated into the build directory: `generated/` and `factory/`. OS generation does not place these artifacts in source directories.

The firmware mounts `/factory` read-only and enables `Platform::read_only_factory`. The SDK remembers factory package locations and records service counts after a complete catalog walk. User package changes invalidate the count. Each launch revalidates its package. Disable this option on writable factory volumes.

[SDK integration and updates](../development/sdk-integration.md).
