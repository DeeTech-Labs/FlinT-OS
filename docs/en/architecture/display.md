[Русский оригинал](../../ru/architecture/display.md)

# Display and recovery

The ST7789 driver (`src/modules/st7789/st7789.cpp`) uses ESP-IDF SPI Master. The board profile specifies initialization commands, orientation and offsets. Spark keeps the panel’s default power and gamma settings. The driver runs on the main application task and waits for SPI/DMA completion before returning from a write. The caller can then reuse the buffer. The driver propagates errors and releases partially initialized resources on failure.

The [Spark display](../hardware/spark.md) has rounded corners with a radius of about 43 pixels. The IgniteSDK renderer uses the entire 280×240 rectangle. At 40 MHz, transmitting the RGB565 pixels alone takes 26.88 ms for a full frame.

## Confirming removal on Spark

In the app list, press and hold an installed package, select “Remove package” and wait for “Remove package?”. Check the full ID, then tap **Remove**. Tapping the same spot twice cancels. PWR dismisses the prompt and consumes the whole click. If display output fails or a pairing code interrupts the prompt, reopen the package details.

When `Core::frameAcknowledgementPending()` returns `true`, Spark transfers a full frame even if the new prompt looks identical to the previous one. The main task calls `Core::notifyFramePresented` after all SPI transfers succeed and the panel and backlight are enabled. A touch recorded before completion or in the same millisecond cannot confirm removal. If scene generation or display output fails, `Core::notifyFrameFailed` cancels the action. Displaying Recovery successfully does not acknowledge the prompt. The driver checks SPI and PWM results without reading the image back from the panel.

## Spark screen timeout

[Timeout selection and wake](input-and-system-ui.md) work on USB power. The main task reads `Core::screenTimeoutSeconds()` from IgniteSDK. Build the firmware and factory packages with the same SDK revision supporting `screen_timeout_s`.

Two seconds before shutdown, the main task starts a 280 ms fade with up to eight steps spaced 40 ms apart. Changes are larger at first and smaller near the end. The backlight holds at a quarter of the last accepted brightness request, rounded down and limited to 1–10%, until shutdown. A touch or button immediately restores the requested brightness. Reduced motion (`reduce_motion=1`) selects the final dim level in a single step.

The main task uses its existing wait. Each step and the off deadline are relative to the last activity. Late work skips expired steps and the scheduler merges identical PWM levels. A static screen at 100% brightness needs up to seven additional wakeups per idle period. Reduced motion adds none. These are scheduled deadlines and may coincide with other work. Dimming requires no new frames, polling loop or extra task.

At the start of a fade the adapter reads the current motion preference from `Core::reducedMotion()`. A PWM failure returns an error to Core and recovery uses the last accepted brightness. A failed fade skips the remaining steps and preserves the original off deadline. While waiting for a frame retry, a new request updates the target and the backlight only turns on after a complete frame.

An active touch or held button postpones shutdown. Clock updates and USB/BLE traffic do not extend the interval. Core schedules the next wake at the countdown deadline even when the panel is off. A pairing prompt, alarm or countdown alert wakes the screen and keeps it on until dismissed or timed out, even with sound muted. Automatic blanking is inhibited during recovery and if Core startup or button interrupt setup fails.

On startup Spark transfers a complete frame with the backlight off. Core reads the stored profile and brightness. The driver applies the first resolved level directly, avoiding a full-brightness flash. If storage is unavailable, the recovery screen can still light up independently.

At 100% brightness, GPIO15 stays high and the LEDC timer is paused. At 0% it stays low. Levels from 1% to 99% use 5 kHz PWM with a 1024-tick period. The backlight and buzzer use separate timers and channels.

The adapter stops PWM with the output low and pauses its timer. It then sends the [ST7789V2 DISPOFF command](https://www.buydisplay.com/download/ic/ST7789V2.pdf#page=196) and invalidates the previous scene. Board power remains latched. The MCU continues running Core, USB and BLE. Both normal rendering and synchronous `Platform::present` skip frames. The adapter remembers brightness requests until wake.

After successful panel shutdown, the adapter calls `Core::notifyDisplayOff()`.
Core closes the flashlight and restores the current brightness policy. This
leaves ordinary apps and the touch guard intact. If brightness restoration
fails, both display paths defer ordinary frames until Core accepts the new
target. The adapter uses Core's retry deadline and sends a full frame before
turning the backlight on.

When the panel is off, automatic brightness pauses its ambient light requests.
Apps and diagnostics still receive their requested samples. On wake from PWR,
a double tap or an alarm, the adapter calls `Core::notifyDisplayWake()` before
preparing the first full frame. Core resumes sampling for automatic brightness
and checks the current backlight level. Until a new reading arrives, the last
confirmed brightness applies within the current profile limit for up to one
second. If no fresh reading arrives, brightness gradually moves toward the
configured fallback level. If panel shutdown fails, sampling continues.

After the backlight and panel both shut down successfully, the main task skips time redraw deadlines on the stock watch face. On an idle face this removes up to 60 deadlines per hour for minutes, or 3,600 with seconds enabled. These deadlines can coincide with other work. Timers, alarms, USB, Bluetooth and apps keep their own schedules. The first full frame on wake shows the current time.

The Spark board profile assigns active-low PWR to GPIO40. After 30 ms debounce, the owner requests a fresh scene even if Core has no dirty event. The adapter writes all 280×240 pixels before `DISPON`, then restores the latest brightness. A failed shutdown triggers an immediate full redraw. If scene transfer, panel activation or backlight activation fails during wake, the owner retries after 100, 500 and 2000 ms. Even if Recovery appears after an SPI failure, the owner requests the normal scene again without waiting for a change in Core. Automatic retries stop after three failed attempts. A new PWR press starts another series.

If the panel is still dark after the last wake retry, the owner tries to shut it down once. It waits for alerts to clear and requires a working wake source. A visible Recovery screen stays on. A confirmed shutdown pauses automatic brightness sampling and re-enables double tap. If the shutdown fails, sampling continues and PWR can start another wake without a loop of automatic retries.

While Recovery is visible, Spark blocks touch and BOOT input to the hidden app. PWR requests a fresh frame without sending a key press to the app. Entering Recovery cancels pending button holds and releases, even if the normal screen returns before the user releases the button. Input and the normal dimming timeout resume after the first successful app frame.

If an app receives a PWR or BOOT press while the screen is dimmed, it receives the matching release even during a backlight repaint. Changing apps or opening Recovery cancels the pending key sequence. Of the two buttons, only PWR wakes a dark screen. Neither button sends a press, hold or release to the app for a gesture started while the panel was off.

After successful panel shutdown the hardware worker checks once for a held finger. It waits for a CST816 interrupt while idle and samples a short contact at intervals of at least 16 ms. After rejecting movement or a long hold it waits for a release interrupt. The gap between taps requires no timer.

Wake requires two contacts lasting 32–192 ms each with a 48–320 ms gap from the first release to the second press. The sum of absolute X and Y displacements may reach 8 pixels from each starting point and 24 pixels between starting points. A sampling gap over 48 ms during a contact or a read error cancels the pair. These software thresholds apply to observed reports. Very brief movement between reads may go undetected.

For a zero-contact report the driver ignores release coordinates. On Spark, try two normal taps and then repeat with a fast slide at the end of the second tap. Movement between two reports can still wake the screen.

The worker signals Core once after the second release. Changing input mode clears recognition state, queued touches and stale I²C results. Recognition is disabled during frame recovery. After a full frame the worker probes for contact even without an interrupt. Input resumes after a valid no-contact report.

Diagnostics report successful Core startup and button interrupt registration in `display_idle_ready`. The `display_state` field reflects command results (`on`, `dim`, `off`, `unlit`, `recovery`, `unavailable`). Actual light output and panel signals require device checks.

## Memory and transfers

The main framebuffer needs 134,400 bytes. The adapter requests PSRAM first and falls back to internal RAM. If the main buffer is in PSRAM, the adapter requests **an additional 134,400 bytes in PSRAM only** at initialization. If the second allocation fails, rendering continues with one buffer and a single window for each dirty region.

The previous scene and the DMA stripe share static internal memory. On Spark this buffer resides in `.dram0.bss` with at least four-byte alignment. The system clears it in RAM at startup to save space in the firmware image. The adapter reads the previous scene before starting the transfer. The same storage then holds up to 1,680 RGB565 pixels (3,360 bytes). Startup, recovery and full-width updates send six rows per transfer, or 40 pixel writes for a full frame. Narrower windows pack more whole rows into each transfer. Non-final stripes contain an even number of pixels. The final stripe has no padding.

## Preparing Apps while idle

After the first built-in clock frame and BLE initialization, the main task
can validate the icons for the first two Apps entries in advance. Each
`appLoop` pass calls `Core::prewarmLauncherIcon()` at most once, with at
least 32 ms until the next deadline. Pending notifications, a controller
read or active touch defer this work. After each attempt the task yields
and checks input and deadlines again.

Validation of one factory package up to 16 KiB is synchronous. Input arriving
during a check can wait for it to finish. If the user opens Apps sooner, the
SDK loads any missing icons on draw. Work between frames is outside
`max_frame_us`. Open files use the existing icon cache slots.

On Spark, an instrumented test injected a drag from (226, 120) to (38, 120)
42 ms later, after the clock had settled. With two built-in tiles, the first
moving frame took 65.29 ms on both cold boots using the old path and 42.40–42.41 ms
on two boots with both icons ready. Each frame sent 43,392 pixels. The idle
checks took 26.3 ms combined, up to 14.3 ms each. These frame times exclude
input processing and opening the preview.

After the icons, the adapter can call `Core::prewarmLauncherPreview()` with
at least 64 ms to the next deadline. It checks for input again between
package validation and Lua startup. Either phase can delay newly arriving
input until that phase finishes. No extra wake or framebuffer is needed.

Core can keep up to 8 KiB of compiled Lua code with the preview. Opening the
factory launcher requests a separate 8 KiB file buffer, revalidates the package
and starts a fresh VM. An early gesture can still load the preview synchronously.

### Spark timing

An instrumented build injected three gestures into Core with two tiles,
Russian labels and motion enabled. Each boot repeated the set three times.
The median launcher activation fell from 36.7 ms in the baseline to 19.9 ms
on both test boots. The final paint took another 9.9–10.0 ms. The median
interval between completed moving frames after release fell from 24.5 to
20.1–20.2 ms. Idle preview preparation took about 34 ms.

For the fast drag above, release at (29, 120) was due 34 ms after the move.
The first transfer finished 42.6 ms after the move in both versions. The
launcher finished its first paint after 297 ms, down from 363 ms. These
measurements exclude touch sampling and require the preview to be ready.

## Updating the scene

1. IgniteSDK computes the dirty region. The adapter draws the first scene in full and skips empty regions. When the new scene exactly matches the opaque end of the previous scene, the adapter repaints only the bounding box of its catalog icons to preserve file checks. This requires a full-screen solid background, matching data and resource revision, and supported operations. With no icons it keeps the displayed pixels and records the new scene.
2. With a previous scene and a second buffer, the adapter compares old and new pixels for regions larger than 4,096 pixels or a changed operation count. An ordinary repaint saves the dirty region. If it covers more than half the screen and the first operation fills the screen with a solid background, the adapter copies only the remaining area and swaps buffers. A full repaint with this background needs no copy.
3. During a horizontal slide, `Core::paint` draws only the exposed strip into the second buffer. The adapter assembles each band in the existing DMA buffer from the previous frame and the new strip, then writes changed columns back to the main buffer. This requires a dirty region larger than half the screen, a fixed opaque background and all other operations moving together by 1–140 pixels in either direction. All other operation fields, data and `resourceRevision` must match. Supported content includes simple shapes, bitmaps, built-in fonts and `CatalogIcon` with a nonzero revision. A revision change forces a full repaint, including after a previously readable icon fails.
4. At widths of 210 pixels or more the adapter compares three columns in bands of up to six rows. A horizontal slide uses five columns and up to four rows instead. Adjacent spans can merge early if the wider rectangle adds at most 256 pixels. A narrow moving edge keeps its own width. The planner keeps up to eight SPI windows. A ninth span triggers a merge of the pair that adds the fewest pixels.
5. The adapter estimates transfer cost in pixels, charging 512 per extra window and 102 per DMA write. If one window costs no more than the proposed set, it sends the original dirty rectangle. Identical pixels require no transfer.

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
