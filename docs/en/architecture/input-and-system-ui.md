[Русский оригинал](../../ru/architecture/input-and-system-ui.md)

# Base applications and touch navigation

Clock is declarative. It refreshes once a minute by default. With Settings → Display → Seconds enabled, the built-in watchface displays HH:MM:SS and refreshes once per second while visible and synchronized. Swipe left anywhere on the default watchface to open Apps. On scripted watchfaces the rightmost 36 px remain reserved for this gesture. The panel tracks the finger, supports cancellation/reversal and can be grabbed during settling. The bar on the right marks where Apps slides in. The built-in watchface stays on the home screen. Apps shows four rows. Returning from an app or swiping in from the watch face restores the previous rows and focus. The list keeps its position in RAM until the watch restarts or the package catalog changes. Tap a row to launch it. Scroll vertically and tap the screen to stop scrolling. Swipe right to return to the watchface. The list reserves the bottom 8 px for Home.

Swipe down from the top of the watchface to adjust brightness and sound. Start in the top 28 pixels and move down at least 48 pixels. Open **Apps → Watch faces** to preview or select an installed face. An Ignite package can contain multiple faces. All faces in a package install and update together. The launcher lists only app components. Holding still for 600 ms on a watchface opens the same chooser. On scripted faces, hold the right edge. Moving more than 8 pixels before the hold triggers cancels it.

Swipe up from the bottom edge of an app to return to the selected watchface. Start higher to scroll. System confirmation prompts keep their own controls.

In Settings, open Display to toggle seconds or animations. In Date & time, tap − or + to change the UTC offset in 15-minute steps. Swipe right to return to the list. Tap Language to switch languages or Bluetooth to control the radio. Bluetooth controls are disabled if the radio is unavailable. See the [system screen layout](https://github.com/DeeTech-Labs/Flint-IgniteSDK/blob/f6d5524f212d28ecf31a27d20e766411c5203115/docs/en/UI-LAYOUT.md). Shared SDK input carries coordinates, pointer ID, generation and monotonic timestamp.

Open **Settings → Power**. Tap the profile you want. The arrow marks the saved choice. You can also switch profiles in Flare.

| Profile | Effect |
|---|---|
| Balanced | Use your preferences. This is the default on first boot. |
| Performance | Request frames more frequently during menu transitions, scrolling and the splash. Reduced motion takes precedence. |
| Economy | Limit brightness to 40%. |
| Watch only | Limit brightness to 20% and use the built-in clock. Swipe down from the top and tap **Exit** to restore Balanced and your saved watch face. |
| Night | Limit brightness to 10% and silence new app sounds. The system alarm and countdown sound unless muted. |

The last three profiles pause background services and disable system animations and seconds on the built-in clock. Switching profiles preserves your preferences and Bluetooth state. When you drag the slider, Quick settings shows the requested brightness. After release it shows the limited level acknowledged by the driver.

In **Settings → Display → Screen timeout**, tap the row to cycle through 5, 10, 15, 30 or 60 seconds of inactivity. The default is 15 seconds. The screen gradually dims two seconds before turning off. With reduced motion it dims in one step. While it is visible, a touch or button restores brightness and performs its usual action.

In **Apps → Countdown**, tap 1, 5 or 15 minutes to start immediately. For a custom interval, tap **Edit**, set the duration, then tap **Done → Start**. Return to the watch face or use another app. The countdown uses monotonic time and stays on schedule across time zone changes. At the deadline, tap **Repeat** or **Stop**. Only one system countdown runs at a time. Restarting the watch clears it. The separately installed **Timer** example counts down only while open.

Open **Apps → Events** using the notebook icon. The optional **Calendar** example has a separate row with a check mark. Swipe left or right to change months. Tap the month title to return to today. Dots mark dates with events. Entries keep their local date and time across restarts and UTC offset changes. They do not wake the display or sound the buzzer.

To wake a dark Spark display, tap twice briefly in the same spot or press and release **PWR**. The system consumes both taps or the first PWR press, hold and release. A single tap, swipe or BOOT press leaves the screen off. Lift any finger already on the screen before tapping again. A Bluetooth code comparison, alarm or countdown alert wakes the display automatically, even with sound muted. [How screen timeout works](display.md).

To prevent accidental taps, swipe down from the top of the watchface, swipe left in Quick settings and tap **Lock touch input**. If the screen goes dark, double-tap or press **PWR** once to wake it. Wait for the lock screen to appear, then press **PWR** to unlock and return to the tools page. You can also hold **Unlock** for two seconds and lift your finger when **Release** appears. Moving off the button or losing contact cancels the hold.

Only `ESP_RST_POWERON` sets `Platform::power_on`. Protected `system.boot/main` animates its mark and restores the selected clock 700 ms after the first scene. Sleep wakeup, software reset, watchdog and brownout skip it. With `reduce_motion=1`, Apps opens on release without moving the clock. The list scrolls without overscroll or inertia and the boot mark appears immediately.

`Platform::system_ui` enables touch messages for operations/errors/pairing. Bytes and phases reflect real operations; before publication, local Cancel rejects subsequent chunks/commit until a new install_begin. Atomic publication already started cannot be cancelled. An owner-thread paint sink presents “Removing data” before synchronous removal; the normal loop then shows the result without an invented percentage. Flare retains permission and dangerous remote-action confirmation. Recovery bounds its failure text and provides USB/Flare instructions using built-in fonts, without Core, filesystem or framebuffer.

The logical viewport stays 280×240. The CST816 interrupt wakes the hardware worker,
which reads coordinates over the shared I2C bus and notifies Core. The Core owner
calls `touchMaintain()` and forwards events through `Core::postInput` before `Core::tick`.
Immediately after `tick`, Core calls `touchPublishGeneration()` so that touches during
the first frame already belong to the newly opened application.
With `FLINT_HAS_TOUCH=0` the CST816 interrupt handler is disabled. [SDK contracts and limitations](https://github.com/DeeTech-Labs/Flint-IgniteSDK/blob/f6d5524f212d28ecf31a27d20e766411c5203115/docs/en/ARCHITECTURE.md).

The first tap on the built-in Apps panel can start while Core launches the menu
shown in the preview. Before the next `tick`, Core checks the generation and contact
start time. A queued touch from the previous generation is eligible only when Core
confirms the transition to that same, fully visible menu. A held finger from the
previous screen or a release on its own cannot trigger a tap. Queue overflow prevents
the remaining reports from the previous generation from crossing this boundary.

The adapter tracks one contact and records the application generation on touch down.
When the CST816 reports an explicit release with one point, the adapter maps that
point to screen coordinates just as it does on touch down. With zero contacts it
uses the last known finger position, so movement between reads may go undetected.
A stationary finger produces no repeat events. Core cancels the gesture on a read
error or invalid coordinates. If the queue is full, only `touch_cancel` is retried
for the original generation. After an application change or a touch error, release
a held finger before starting another gesture.

Active reads are at least 16 ms apart. The idle controller waits for an interrupt.
The hardware worker makes [up to three attempts to recover the CST816](../hardware/sensor-service.md)
after a failure. `touch_ready` becomes `1` after the first valid report and is `0`
during reset. `CapTouchEvents` and `CapInteractiveUi` describe API support.

Diagnostics count merged reports in `touch_coalesced` and contact-cancelling queue overflows in `touch_overflows`. Under pressure the queue keeps the initial contact and two recent positions for velocity. `touch_max_us` measures the longest Core input pass, including Apps preview preparation.

The [Spark profile](../hardware/spark.md) defines the GPIO and
the `(raw_y, 239 - raw_x)` transform in `[modules.cst816]`. The selector generates
`board/device_touch.h` with `FLINT_TOUCH_CONFIG` and `FLINT_TOUCH_TRANSFORM`.
A mismatch with the display dimensions fails compilation. Host tests cover lifecycle, queue saturation, registers and failure cleanup; electrical operation, physical gestures and power remain unverified.
