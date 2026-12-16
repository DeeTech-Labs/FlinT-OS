[Русский оригинал](../../ru/architecture/display.md)

# Display and recovery

The display uses a native ST7789 driver (`modules/st7789/st7789.cpp`) over ESP-IDF SPI Master. Power/gamma commands, orientation and offsets belong to the board profile. The driver is owned by the main application task; synchronous SPI/DMA completion allows immediate reuse of the scanline buffer. Initialization and transfer errors propagate to the caller, and partially initialized resources are released.

The IgniteSDK renderer and dirty-region calculation are preserved. The RGB565 framebuffer needs 134,400 bytes, preferring PSRAM with an internal-RAM fallback. The previous scene and DMA stripe share the same static storage. After calculating the dirty region, the adapter reuses the storage for pixels and restores the scene only after all transfers succeed.

On Spark the stripe holds 560 RGB565 pixels (1,120 bytes). Startup, recovery and full-width updates send two rows per transfer. Narrower windows pack more whole rows into the same buffer. Non-final stripes contain an even number of pixels; the last stripe sends only the remaining pixels, without padding. For example, a 13×9 update takes one pixel transfer instead of five. This counts pixel transactions, not the window commands or elapsed time.

Initial fill and recovery use the same storage independently of the framebuffer. `DISPON` follows the initial background fill. If the fill or the command fails after panel initialization, the next complete scene or recovery frame attempts to turn on the display. No scene is cached until the panel is enabled. Recovery uses IgniteSDK's built-in `Body` font without packages. Its redesigned layout separates a title, bounded failure reason and USB/Flare recovery instructions, using colors aligned with the base screens. It needs no full framebuffer, filesystem or Core instance.

CMake enables `CONFIG_COMPILER_OPTIMIZATION_CHECKS_SILENT` only for `esp_driver_spi`. Argument checks and error returns remain enabled; detailed `ESP_RETURN_ON_*` and `ESP_GOTO_ON_*` messages inside this component are omitted. Assertions, ISR placement in IRAM, other SPI messages and diagnostics in other components are unchanged. FlinT still handles and logs returned errors. This reduces IRAM validation code at the cost of less detailed low-level SPI diagnostics.

Host driver checks (SPI/GPIO simulation, no device access):

```sh
cmake -S tests/host -B build/display -DCMAKE_BUILD_TYPE=Debug
cmake --build build/display --config Debug
ctest --test-dir build/display --output-on-failure -C Debug
```

The tests compare pixels against the portable renderer and cover addressing, panel settings, dirty regions, transfer failures, resource cleanup and recovery after allocation failure. They do not verify SPI electrical behavior, physical orientation, tearing or device performance. Lua, LittleFS and package formats are unchanged.
