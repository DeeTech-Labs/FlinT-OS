# Changelog

All notable changes to **FlinT OS** are documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project aims to follow [Semantic Versioning](https://semver.org/spec/v2.0.0.html)
for firmware (`FLINT_OS_VERSION_*` / git tags).

## [Unreleased]

The second 0.4.0 preview uses IgniteSDK `6581725`. It keeps OS API 1 and Companion protocol 1.

### Added
- Set the local date and time directly on Spark. Confirm the displayed value with a separate tap. If the RTC write cannot be confirmed, check the time after restarting. The date of the last confirmed Companion sync is preserved.
- Install World Clock v4 to recognize manually set time and keep saved offsets. Update the firmware and factory packages together for Settings v12 and Status v11.
- Spark’s one-minute `--quick` report now records available display, BLE, Lua, touch, worker, I²C and USB activity alongside each memory sample.
- Install Notes through Ignite Hub to keep up to four short notes on Spark. The firmware now supports the bounded UTF-8 cursor for apps that request it.
- Set a separate fallback level for automatic brightness in Settings → Display → Brightness. Update the Spark firmware and factory packages together.
- Hold a row in Apps and lift to see its details. User packages can be removed after confirming the full ID. Press PWR to return to the list without opening the highlighted app.
- Start Spark in safe mode for one session by holding PWR through reset, then releasing and tapping it again at the bilingual prompt.
- Install Device Info through Ignite Hub to see the Spark model, screen size, build ID and active power profile. The app updates on language and power changes without polling.
- Swipe left below the brightness slider in Spark quick settings to use the screen as a flashlight or see live Bluetooth status, including advertising, connections and radio errors. Flash the matching factory image for `system.status` v9.
- Install World Clock separately to compare local time with up to three UTC offsets. The app follows time and format changes without reopening.
- Unlock touch input on Spark with PWR or a two-second hold and release. When the display is off, a double tap or the first PWR press wakes it with the guard still active.
- Wake the Spark screen with two short taps in the same spot. The watch consumes the wake gesture before resuming app input. PWR also wakes the screen.
- Measure Spark IMU axis directions in six stationary positions and review device sample intervals offline with [check_imu_poses.py](docs/en/development/testing.md#spark-imu-orientation).
- Select Balanced, Performance, Economy, Watch only or Night on Spark or in Flare. Brightness limits, background service pauses and reduced motion follow the selected profile. Watch only has a local exit through Quick settings.
- Check the last confirmed time sync in Settings → Formats or read it from Companion. A failed or late RTC confirmation keeps the previous date. Update the firmware and factory packages together.
- Observe Spark over USB for 72 hours with a timestamped memory report, session checks and detection of USB disconnects and sampling gaps, including Linux host suspend. A separate one-minute mode checks the setup. See [endurance testing](docs/en/development/testing.md).
- Check both OTA slots against the built firmware in CI. Report remaining bytes and percentages, warn at 10% headroom and reject oversized images. Report fully erased blocks in the LittleFS factory image separately.
- Check 100 Spark USB Companion sessions with explicit close acknowledgments, firmware identity checks and a JSON report of timings and available counters. See [USB session testing](docs/en/development/testing.md).
- Open Events on Spark to save up to 16 local entries, with up to three per date. Entries survive a restart and have no alerts or external synchronization.
- Start a system countdown on Spark, leave the app and get a visible alert at the deadline even with sound muted. Pause, repeat or stop it from the watch. The countdown lasts until Core restarts.

### Changed
- Place Spark’s 3,360-byte display buffer in zero-initialized internal RAM to save firmware space. Startup, rendering and Recovery share the same DMA buffer.
- Let idle declarative watch faces skip hidden redraws and reduce wake-ups in the Events month view. Shared glyph masks reduce firmware size while preserving font metrics and pixels.
- Use **Display**, **Date & time** and **Power** in Settings on Spark. Bluetooth and Language are available in the main list. Open **Display → Brightness** to compare the saved level with the level confirmed by the driver. Update the firmware and factory image together for `system.settings` v11 and `system.status` v9.
- Pause Spark’s automatic brightness sampling while the panel is off. Apps and diagnostics retain their own sampling schedules.
- Countdown now updates individual time fields to reduce Lua memory pressure while the timer runs. Flash the matching factory image to install `system.timer` v2.
- Swipe down from the watch face to turn Economy on or return to Balanced. Watch only has separate Exit and Economy buttons. Changes to time and date formats from Companion now update open Events screens and preserve unsaved edits.
- Use IgniteSDK `3a8b669` for Spark. Choose 12 or 24 hours, date order and first weekday in Settings → Date & time. The stock clock, preview and Events follow the selection. Installing the new firmware requires a matching factory image. User data and the partition layout are unchanged.
- Skip minute and second redraw deadlines for the stock Spark watch face while the panel is off. Waking the display draws a full frame with the current time.
- Update IgniteSDK to `746ad0a`. Failed package replacements preserve the partial upload and interrupted updates keep the previous rollback target. A rejected watch face selection restores the foreground. Tapping the Apps scroll indicator no longer opens a row. Flash the firmware and factory image together.
- Pin IgniteSDK `c9ff0ab` for the 14-package Spark factory image, including `system.calendar`. Classic and Orbit preview the captured local time and UTC offset together. Apps uses less Lua memory on startup and restores the last four visible rows until a catalog change or restart. A failed removal keeps the selected roles, permissions and autostart settings if the package remains installed. Update the firmware and `factory.bin` together. The partition layout is unchanged.
- Use IgniteSDK `205a991` for Countdown and preserve the first touch if the watch face chooser is replaced before the next frame. Update the firmware and factory image together.
- Integrate the full-screen app list, Watch faces chooser, quick settings and alarms with IgniteSDK `4a051c3`. Rebuild the application and factory image together. A muted alarm still wakes the display. Read reduced motion from Core and use event-driven RTC recovery on Spark.
- Pin IgniteSDK `9f604a7` for the screen timeout setting in Settings and the authenticated Companion API. The default is 15 seconds.
- Spark leaves the battery ADC off by default. Enable `CONFIG_FLINT_BATTERY_CONNECTED` only with a connected battery. When enabled, a missing or stale voltage reading keeps the last service power decision until a fresh sample arrives.
- The USB installation check now verifies rejection and retry of a corrupted transfer and exercises both unavailable and successful rollback. The JSON report records foreground Lua dispatches while Operations covers the app.
- Check the linked Spark ELF for Wi-Fi driver code before generating firmware. The build fails if it finds driver functions or cannot verify the symbols. USB and BLE remain available.
- Speed up the swipe from the watch face to Apps on Spark. Pin IgniteSDK `f73d57a` to reuse compiled launcher code and shorten the transition. Send fewer pixels across SPI by keeping moving edges separate from labels.
- Prepare the built-in Apps preview while Spark is idle with IgniteSDK `b214d7a`. Repaint just the icon region when the final launcher scene matches the visible preview.
- Prepare the first two Apps icons between frames on Spark with IgniteSDK `fb80cbf`. Defer each check while touch, input or scheduled work needs attention.
- Reduce Spark slide latency by reusing the DMA stripe during comparisons and grouping changed pixels into up to eight SPI windows. Pin IgniteSDK `288afbc` for clipped icon reads, immutable factory icon reuse and a smoother finish when opening Apps. Accept fresh taps during launcher activation while keeping held contacts bound to their original generation.
- Pin IgniteSDK `5a5e81c` for swipe home from the bottom edge, optional clock seconds, instant panel changes in Reduce motion mode and faster service lookups. The built-in clock no longer takes up a tile in Apps. Update the firmware and generated factory partition together.
- Reuse pixels on horizontal transitions and send fewer unchanged pixels over SPI. A second frame uses 134,400 bytes of PSRAM when available. The previous rendering path remains available without it.
- Use the onboard display, touch, IMU, RTC, battery ADC, backlight, buzzer and buttons by default on [FlinT Spark](docs/en/hardware/spark.md). Regenerate local SDK configuration for 16 MiB flash and octal PSRAM. Partition offsets and background limits are unchanged.
- Rotate Spark's landscape display and touch coordinates together by 180°. The board generator accepts both landscape orientations and validates the ST7789 address mode.
- Spark reports the profile ID `flint_spark` over Companion. Update Flare and the firmware together using IgniteSDK `92273cc`. Declarative clock faces now accept swipes from the center. The launcher caches catalog rows and batches icon reads.
- Prefer PSRAM for general allocations larger than 4 KiB and reserve 64 KiB of internal memory for internal-only requests. Application memory checks remain in place.
- Pin IgniteSDK `80718d7` for package recovery, fairer background scheduling, bounded service memory and text updates, reliable IPC completion notifications under queue pressure, fewer package reads, and faster RGB565 drawing. The SDK contract, package formats, and factory source assets are unchanged.
- Avoid scheduling another Core pass when a USB reply or event finishes and no buffered request remains; partial writes and pending requests still make progress.
- Release USB parser and outgoing frame storage when a physical session closes, rather than retaining unused frame buffers between connections.
- Drive the display at 40 MHz and send six rows per DMA transfer. A full frame takes 40 pixel transfers. Spark defaults to a 240 MHz CPU clock.
- Coalesce repeated touch reports and intermediate motion under load while preserving release and cancellation. Expose touch processing time and queue counters in Companion diagnostics.
- Mount LittleFS before checking for erased user storage. Fresh Spark storage is checked with 1 KiB reads, while an already mounted volume skips the raw scan entirely. Nonempty volumes are still never autoformatted.
- Pin the SDK fix that refreshes dispatch time after autostart loading, preventing an immediate invalid_state fault on advancing real clocks; stopped instances report zero current memory.
- Keep local device-run results outside published documentation; retain reusable verification instructions and remove stale report links.
- Integrate optional SDK text boxes and explicit system/example layouts with development contract `0x20261115`; rebuild matching firmware, desktop tools and packages together. Unbounded text remains available to application authors.
- Refresh RU/EN onboarding, build/test/contributor routes, user recovery and extension guides against the implemented shared SDK contract.
- Integrate SDK `8d53e1b` / breaking contract `0x20261115` and FLM3 component manifests; rebuild firmware and factory packages together. Installed incompatible package data and grants are retained.
- Move shared I2C/ADC and touch/RTC access to one demand-driven hardware worker with bounded mailboxes, recovery generations and prioritized touch; remove the former Core-task sensor polling and direct measurement helpers.
- Integrate the SDK sensor/RTC/output contract and reject incompatible SDK configurations early. See [sensor integration and hardware acceptance](docs/en/hardware/sensor-service.md).
- Configure each device with one self-contained `device.toml`, including panel parameters; discover profiles automatically, generate C++/CMake settings and exclude unselected hardware drivers. Device tooling now requires Python 3.11 or newer.
- Integrate the pinned SDK icon/touch/UI contract and generate registries and factory packages in the build directory without rewriting SDK sources.
- Render the application grid with 48 px color/theme icons, clipped alpha composition and bounded resource caching; rebuild factory packages for FLM3/FLIM v2.
- Move firmware sources to `src/`, board/version settings to `config/`, and branding/documentation assets to `resources/`; group RU/EN documentation by topic and generate board/version/factory artifacts in build directories. Preserve local `menuconfig` settings in `config/sdkconfig`.
- Swipe left anywhere on the default clock to open Apps. The app grid supports inertial scrolling and includes Settings with English and Russian labels.
- Show a protected factory Ignite splash only on physical power-on, then restore the selected clock without blocking command handling.
- Display actual transfer/verification progress, package-operation results, application failures, pairing comparisons and access-change notices. Keep confirmation in Flare and recovery independent of package storage.

- Require ESP-IDF 6.1.0 or newer; pin the firmware CI build to 6.1.0.

- Replace LovyanGFX with a board-specific ST7789 driver using ESP-IDF SPI Master and synchronous DMA completion. Preserve RGB565 rendering, dirty regions, panel settings and deferred display enable; render recovery with built-in SDK glyphs and a static scanline buffer.
- Share display scene-cache and DMA scanline storage while preserving dirty-region rendering and framebuffer-independent recovery.
- Reduce SPI validation code in IRAM by omitting detailed ESP-IDF check-macro messages only in `esp_driver_spi`; retain argument checks, error returns, assertions and FlinT error handling.

### Added
- Spark fades the backlight over 280 ms starting two seconds before the [configured screen timeout](docs/en/architecture/input-and-system-ui.md) and turns off the panel output and backlight. Reduced motion dims in one step. Input immediately restores brightness. A failed PWM update preserves the last accepted brightness for recovery. PWR wakes the screen without activating the app. A failed wake transfer retries the full scene up to three times, even on a static watchface. Pairing prompts wake it automatically. Core, USB and BLE stay active. Build firmware and factory packages together with an IgniteSDK revision supporting `screen_timeout_s`.
- Cooperative background-service admission using live internal heap, a model-wide memory/CPU pool, low-voltage pause policy and a factory Services screen for offline start/stop/pause/autostart/revoke. Spark limits are provisional until physical measurements.
- System battery-voltage freshness, verified asynchronous RTC write/readback, debounced focused buttons, muted/rate-limited buzzer control and diagnostic scheduling counters.
- Add shared-I2C QMI8658C/PCF85063A drivers, calibrated battery ADC, PWM backlight/buzzer and GPIO power/buttons.
- Add optional BMP280/BME280 forced measurements and VEML7700 ambient light readings with Core deadlines and no periodic polling. Document module usage in headers under `flint::modules`.
- Add Core-task touch input with generation-safe cancellation, bounded active sampling and a gated CST816 driver.
- Protocol v1 correlated settings/face commands with validation and atomic persistence.
- Persistent Studio face with configurable colors, text placement and 16x16 icon.
- NimBLE companion GATT service for INFO/STATUS/TIME with bounded indications.
- Shared USB/BLE application dispatcher and application-task command queue.
- Companion face with persistent quick note, autonomous focus timer and PC metrics.
- USB-only Companion command authorization and find-watch status indicator.
- Companion protocol and pairing limitations documented.


### Fixed
- Diagnostics and Spark’s `--quick` report now identify main task notification timeouts as `core_wait_timeouts`. The counter includes expired immediate waits and excludes successful zero-bit notifications.
- Keep Recovery input from launching a hidden app on Spark. PWR requests a new frame. Pending button holds and releases are cancelled when Recovery appears.
- Require a new tap after Spark finishes displaying the Launcher removal prompt. A failed display transfer or backlight activation cancels the prompt, including when Recovery appears.
- Return Spark to sleep if the screen stays dark after all wake retries. A confirmed shutdown pauses automatic brightness sampling and restores double-tap wake. Visible Recovery screens stay on.
- Restore the previous screen when saving a new launcher or Settings assignment fails. Avoid redundant display updates while the brightness editor is idle or waiting for a driver retry.
- Keep an app's temporary brightness level when sound is toggled. Watch faces now show the saved mute setting even if the buzzer driver reports an error. A failed language change leaves the previous selection intact.
- Close the Spark flashlight on successful display shutdown. A double tap or PWR wakes the clock at the current profile brightness. If restoration fails, delay ordinary frames until Core accepts the brightness and transfer a full frame before lighting the panel.
- Resume Bluetooth advertising on Spark when a quick re-enable cancels shutdown after a disconnect. Turning Bluetooth off clears a startup error after successful cleanup. If GATT setup and cleanup both fail, the watch keeps the error visible and blocks Bluetooth changes until restart.
- Report support for grouped touch samples so Ignite Hub can check World Clock v3 before transfer. Update Spark firmware before installing packages that require `CapTouchBounds`.
- Use the final CST816 touch position when a release reports one. Lifting outside Unlock after a hold now leaves the Spark touch guard active, and fast swipes keep their endpoint.
- Keep the Spark backlight off through panel setup until Core supplies the saved brightness and profile limit. Allow the recovery screen to light up if startup fails.
- Count confirmed USB disconnects even when Spark reconnects before the main task runs. Brief SOF lapses remain a separate diagnostic.
- Preserve SDK link examples inside block quotes and lists during documentation checks and updates. The host checker and tooling tests now use CommonMark. Install their dependency with `python3 -m pip install -r tools/requirements-docs.txt`.
- Keep literal links and line endings in Markdown code fences intact when synchronizing SDK links. The checker ignores example links, headings and HTML anchors in backtick and tilde fences.
- Open the Events guides and other SDK documentation at the pinned revision on GitHub. Check the destinations and anchors locally even when the submodule is initialized.
- Correct the device guide to show how to turn Bluetooth back on in Spark Settings or through Flare over USB. Match the service, clock and recovery instructions to the controls in both languages.
- Deliver the matching PWR or BOOT release when Spark recovers from a backlight failure during a press. A press that only wakes the screen still sends no button events to the app.
- Verify recovery to the selected clock and component in the USB Lua smoke test, including watch faces that keep their own Lua VM. The test also checks that the saved clock and the original foreground app are preserved.
- Require `logic_count` to increase across at least two active samples in the [USB installation check](docs/en/development/testing.md). Dispatches before the commit and replies after its acknowledgment can no longer produce a false pass.
- Wake Core when Spark first receives valid RTC time after startup or a failed read. Retry transient RTC failures and discard old readings during time synchronization.
- Hold the Spark backlight continuously high at 100% brightness. Only intermediate levels use PWM. The dedicated backlight timer pauses at either endpoint.
- Keep the running app across Python Companion reconnects on Spark over Linux USB. The Lua board check waits for the installation notice to close, refuses occupied test IDs and removes the packages it creates even when a test fails.
- Pin IgniteSDK `6534eb5` so an invalid RTC prompts for synchronization, small manual brightness adjustments take effect, app updates repaint changed resources and package rollback, recovery and service cleanup report accurate results. Explicit cancellation releases upload space. Disconnected transfers can still resume.
- Recover Spark touch input after transient startup or read failures. Cancel interrupted gestures and retry CST816 initialization up to three times without resetting the shared I2C bus, RTC or IMU.
- Limit active CST816 readings to one per 16 ms. Contact state changes wake the hardware worker, and repeated interrupts leave the next read deadline intact.
- Keep the first gesture after startup or an application change, even when the touch controller reported an idle sample in the previous screen. A held contact still cannot cross application boundaries.
- Deliver IPC messages queued during a service pause or immediately after resume, including the low-energy exit notification.
- Start the optional PWM buzzer when ESP-IDF accepts the frequency. Report frequency errors before resuming an idle timer or changing the tone deadline.
- Drive the optional PWM buzzer and backlight low before pausing their timers, so switching them off no longer depends on another PWM cycle.
- Preserve installed packages and rollback versions after transient storage errors or a boot without PSRAM. A compatible update still requires the same publisher and a newer version.
- Read generated board and SDK files from the selected build directory when configuring the firmware with `cmake -S . -B build/...` from the repository root.
- Reject module assignments to GPIO19 and GPIO20 in `device.toml` before generating board files, preserving the ESP32-S3 USB Serial/JTAG connection used by Companion.
- Publish verified RTC time and write completion together, without reading the clock a second time after a successful verification.
- Prevent the hardware worker from sleeping for the maximum timeout when preemption crosses a sensor deadline while computing its wait.
- Let the next complete scene or recovery screen turn on an initialized ST7789 if the startup fill or display-on command failed, instead of leaving the screen blank until reboot.
- Keep power hold asserted if worker creation fails, invalidate old touch acquisitions across app generations, and attempt ALS shutdown after cancellation/errors without exposing raw readings through ordinary diagnostics.
- Register the indication characteristic with the access callback required by NimBLE; without it GATT setup failed and the board did not advertise.
- Initialize the security key-store callbacks and require encrypted subscription before protocol exchange.
- Reserve a NimBLE key-store slot for pre-pairing capacity checks while keeping runtime bonding disabled.
- Retry USB driver allocation on reconnect after temporary memory exhaustion, without requiring a second cable cycle. Stop after two retries or on a non-memory error.

## [0.2.0] - 2026-08-07

### Added

- Dirty-aware community face template (`community/face_template.cpp.example`) and FACES.md paint contract notes
- Host tests for `date_fmt`, day-mode hour/profile, and `tools/gen_*` schema smoke (`tests/host/`, `tests/tooling/`)
- GitHub Action `host-tests` on PR / `main` (host C++ + unittest)
- `DAY_MODE_WAITING` path when `!hasTime` (neutral profile; no synthetic noon → day)
- Shell overlay modules `shell_picker` / `shell_settings` (split from monolithic shell)
- CONTRIBUTING codegen section and Keep a Changelog `CHANGELOG.md`
- Configurable date format and separator in settings (DMY/MDY/YMD, `.` `/` `-`)
- JSON board hardware profile catalog (`tools/gen_board_catalog.py`) for FlinT Spark and future boards
- LittleFS asset pack (`core.flintpack`) with RSSI Wi‑Fi icons
- `cfg` LittleFS partition for UI prefs and soft-clock persistence (separate from asset `storage`)
- Community docs under `docs/` (architecture, faces, ESP‑IDF, modules) and contributor templates

### Changed

- Partial present: GRAM window + per-row `writePixelsDMA(w)` with FB stride
  (SPI = w·h·2, not full panel); multi-rect uses one panel txn; DEBUG_LEVEL≥2
  logs avg present µs / w×h / px
- Digital face presents only changed time glyphs (not full timeBand); AM/PM is
  a separate rect; time-font metrics cached across layout rebuilds
- `wifiNetBars()` returns maintain()/link-event cache (no `get_ap_info` per
  FaceContext); resident asset pack prefer-cap + 4-slot status icon decode cache
- Colon MOTION dirty only on fade-quantum change; time glyph path sets font once
  per batch
- UiTok design space / safe inset come from board `canvas.max_*` and `safe_inset` via `board_config.inc`
- Prefs dirty contract: `FLINT_EVT_SETTINGS` is soft → `onTick` (no paired `FORCE_REDRAW`)
- Digital face layout helpers + UI geometry tokens for time / AM·PM / date bands
- Retarget ST7789 panel to 240×280 with safe-area insets for rounded glass
- Tighten display path and shrink runtime footprint
- Keep Face API / pack / digital face version fields at 1 for pre-release

### Fixed


- Event bus logs when `flintEventSubscribe` rejects (full table / null handler)

### Removed

- Weather stack and HTTP client dependency

## [0.1.0] - 2026-08-05

Initial tagged release of **FlinT OS** for **FlinT Spark** (by **DeeTech Labs**).

### Added

- ESP‑IDF application with shell, settings, and event-driven faces
- Soft clock with SNTP sync, timezone DB, and brand splash
- Day modes with palettes, digital face, and glance hooks
- UI design tokens, overlay chrome, and motion helpers
- i18n catalog (en_US / ru_RU) and Face SDK surface for community faces

[Unreleased]: https://github.com/DeeTech-Labs/FlinT-OS/compare/v0.2.0...HEAD
[0.2.0]: https://github.com/DeeTech-Labs/FlinT-OS/compare/v0.1.0...v0.2.0
[0.1.0]: https://github.com/DeeTech-Labs/FlinT-OS/releases/tag/v0.1.0
