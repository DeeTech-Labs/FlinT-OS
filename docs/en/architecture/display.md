[Русский оригинал](../../ru/architecture/display.md)

# Display and recovery

The ST7789 driver (`src/modules/st7789/st7789.cpp`) uses ESP-IDF SPI Master. The board profile defines power and gamma commands, orientation and offsets. The driver runs on the main application task and waits for SPI/DMA completion before returning from a write. The caller can then reuse the buffer. The driver propagates errors and releases partially initialized resources on failure.

The [Spark display](../hardware/spark.md) has rounded corners with a radius of about 43 pixels. The IgniteSDK renderer uses the entire 280×240 rectangle. At 40 MHz, transmitting the RGB565 pixels alone takes 26.88 ms for a full frame.

## Memory and transfers

The main framebuffer needs 134,400 bytes. The adapter requests PSRAM first and falls back to internal RAM. If the main buffer is in PSRAM, the adapter requests **an additional 134,400 bytes in PSRAM only** at initialization. If the second allocation fails, rendering continues with one buffer and a single window for each dirty region.

The previous scene and the DMA stripe share static internal memory. The adapter reads the previous scene before starting the transfer. The same storage then holds up to 1,680 RGB565 pixels (3,360 bytes). Startup, recovery and full-width updates send six rows per transfer, or 40 pixel writes for a full frame. Narrower windows pack more whole rows into each transfer. Non-final stripes contain an even number of pixels. The final stripe has no padding.

## Updating the scene

1. IgniteSDK computes the dirty region. The adapter draws the first scene in full and skips empty regions.
2. With a previous scene and a second buffer, the adapter compares old and new pixels for regions larger than 4,096 pixels. An ordinary repaint saves the dirty region. If it covers more than half the screen and the first operation fills the screen with a solid background, the adapter copies only the remaining area and swaps buffers. A full repaint with this background needs no copy.
3. For horizontal motion, the adapter can copy the overlapping part row by row and call `Core::paint` only for the exposed strip. The dirty region must cover more than half the screen, the solid background must stay fixed and all other operations must move together by 1–140 pixels in either direction. All other operation fields, data and `resourceRevision` must match. Supported content includes simple shapes, bitmaps, built-in fonts and `CatalogIcon` with a nonzero revision. A revision change forces a full repaint, including after a previously readable icon fails.
4. The adapter compares pixels in bands of up to six rows and merges changed spans into at most eight SPI windows. Each extra window counts as 512 pixels in the cost estimate. If the plan needs more than eight windows or would save 20% or less, the adapter sends the original dirty region as one window. If all compared pixels match, it skips the transfer.

## Failures and recovery

The adapter caches the scene only after all windows have been sent successfully and the panel is on. If setting a window or writing pixels fails, it discards the cached scene and attempts to display recovery. The next scene gets a full repaint even if some windows reached the panel.

Initial fill and recovery use the same DMA stripe. `DISPON` follows the initial background fill. If the fill or the command fails, the adapter retries enabling the panel after the next complete scene or recovery frame. If the main framebuffer is unavailable, the adapter displays recovery using the built-in IgniteSDK `Body` font and the DMA stripe. It needs no filesystem, packages or Core instance. The layout separates a title, bounded failure reason and USB/Flare recovery instructions, using colors aligned with the base screens.

## Diagnostics

- `display_shifted` counts successfully completed frames that reused shifted pixels. `display_frames` counts scene paint calls, including attempts followed by a transfer failure.
- `raster_max_us` measures peak time in `Core::paint`. `copy_max_us` and `copy_total_us` include buffer preparation, shifting, comparison, window planning and copying into DMA storage. `spi_max_us` and `spi_total_us` cover window setup and pixel writes. The maxima may come from different frames.
- `display_pixels` and `display_transfers` count successful scene pixel transfers in pixels and writes, respectively. They exclude initial fill and recovery.

CMake enables `CONFIG_COMPILER_OPTIMIZATION_CHECKS_SILENT` only for `esp_driver_spi`. Argument checks and error returns remain enabled. Detailed `ESP_RETURN_ON_*` and `ESP_GOTO_ON_*` messages inside this component are omitted. Assertions, ISR placement in IRAM, other SPI messages and diagnostics in other components are unchanged. FlinT still handles and logs returned errors. This reduces IRAM validation code at the cost of less detailed low-level SPI diagnostics.

## Host checks

The tests simulate SPI and GPIO without device access.

```sh
cmake -S tests/host -B build/display -DCMAKE_BUILD_TYPE=Debug
cmake --build build/display --config Debug
ctest --test-dir build/display --output-on-failure -C Debug
```

The `st7789_display` test compares frames against a full repaint by the portable renderer, including shifts in both directions. It covers addressing, panel settings, multiple windows, transfer failures, resource cleanup, single-buffer operation and recovery after allocation failure. It does not verify SPI electrical behavior, physical orientation, tearing or device performance. Lua, LittleFS and package formats are unchanged.
