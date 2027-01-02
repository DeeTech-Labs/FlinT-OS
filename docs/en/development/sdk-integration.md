[Русский оригинал](../../ru/development/sdk-integration.md)

# SDK and touch/UI integration

The OS uses the SDK pinned in `platform/` with `ContractRevision=0x20261115` and `DeviceProfile="flint_spark"`. Connecting requires a Flare build with the same profile ID. `FLINT_PLATFORM_DIR` is available for deliberate SDK development. See [sensor service](../hardware/sensor-service.md).

```sh
idf.py -B build/sdk-integration -DSDKCONFIG=build/sdk-integration/sdkconfig -DIDF_TARGET=esp32s3 build
```

SDK owns generation: `cmake/FlintGenerate.cmake` creates registries and packages under `<build>/generated/sdk/`. OS searches generated headers before source headers and builds `factory.bin` from the same SDK's system packages. Firmware skips examples and does not rewrite SDK sources. See the [SDK guide](https://github.com/DeeTech-Labs/Flint-IgniteSDK/blob/1758b01b8d326703092b95f7d2377d81a9c899ec/docs/en/SDK.md#generation-without-source-tree-writes).

When updating the SDK, stage the revision with `git add platform`. Run `python3 tools/check_docs.py --sync-sdk-links`, review the changes to the README and guides, and stage the updated documents in the same commit. Without this flag the checker only reads files.

Install the documentation checker dependency with `python3 -m pip install -r tools/requirements-docs.txt`. It uses CommonMark block boundaries to skip code examples inside quotes and lists, including indented code and backtick or tilde fences. Synchronization preserves the original line endings and the bytes of each example.

IgniteSDK `b22ca85` generates 14 factory packages for Spark. The 192 KiB `factory` partition must fit the packages and LittleFS metadata. With Lua and the Spark background policy, the stock Apps list has six entries. Only `system.calendar/main` appears as **Events**. The day, editor and keyboard views open within the app. Events are saved to the package’s private file in `storage`. Each view fits the same 48 KiB internal memory and 4096-instruction limits. The `display_settings` host test opens Events from Apps, saves an entry and checks that the display stays off at its scheduled time.

On another machine, initialize the pinned SDK with `git submodule update --init --recursive`. Flare pins its SDK independently; when developing the two together, check each pin and the shared contract. See [testing instructions](testing.md); keep local results in `temp/` and the task report.

The contract uses FLM3 and FLIM v2; older packages must be rebuilt. Binary protocol framing and the partition layout are unchanged. Application-only OTA does not update factory packages: firmware and `factory.bin` must come from the same SDK tree.
