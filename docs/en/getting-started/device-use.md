# Using the device and recovery

[Index](../README.md) · [Canonical Russian](../../ru/getting-started/device-use.md) · [Flare steps](https://github.com/DeeTech-Labs/Flint-Flare/blob/main/docs/en/USER-GUIDE.md)

The `flint_spark` profile targets [FlinT Spark on ESP32-S3](../hardware/spark.md).
Check board markings, memory and GPIO before flashing.
Use an updated Flare build supporting `DeviceProfile="flint_spark"` to connect.

When the screen is off, press **PWR** briefly or tap the same spot twice in
quick succession. Lift your finger fully between taps. Once the picture
appears, tap again to select an item. If touch input is unavailable,
use **PWR**.

Swipe left from anywhere on the default watch face, including the center, to open the app list.

You can install Ignite packages on a compatible preflashed device. Connect the watch with
a USB data cable, open **Connection** in Flare, select the port and click **USB**.
Wait for the watch details. For a contract mismatch, check the firmware, factory image,
Flare and SDK versions. Keep your data. First-time BLE pairing requires confirmation
over a trusted USB connection. See the Flare guide for the full steps.

## Apps, access and services

In **Apps**, hold a row for at least 0.6 seconds and lift your finger to see the app's version, publisher and package ID. Press **PWR** to return to the list without launching the app.

For an installed app, tap **Remove package** and check the full ID. Choosing **Remove** deletes every app, watch face, service and saved data in that package. **Cancel** occupies the previous button's position. You can also press **PWR** to leave the confirmation. Factory apps have no removal button.

Install [Device Info](https://github.com/DeeTech-Labs/Flint-IgniteSDK/blob/6581725c3258f1d7e7bf40a288f9e6d94903ec14/docs/en/DEVICE-INFO.md) in Ignite Hub to view the model, screen size, build ID and power profile. The build ID identifies the firmware image. A profile or language change refreshes the open app without polling. If the firmware lacks grouped touch samples or preference notifications, update the watch and reconnect before installing.

Install [Notes](https://github.com/DeeTech-Labs/Flint-IgniteSDK/blob/6581725c3258f1d7e7bf40a288f9e6d94903ec14/docs/en/NOTES.md) through Ignite Hub and open **Apps → Notes**. Save up to four local notes of 14 characters each. Removing the package deletes all four notes.

To compare times in different cities, install the separate
[World Clock](https://github.com/DeeTech-Labs/Flint-IgniteSDK/blob/6581725c3258f1d7e7bf40a288f9e6d94903ec14/docs/en/WORLD-CLOCK.md) package with Flare.
Version 4 recognizes manually set time. Install it over version 2 or 3
to keep your saved offsets. Version 4 requires grouped touch samples
(`CapTouchBounds`). If Ignite Hub reports that the watch lacks this capability, update the Spark firmware and reconnect before retrying.
Open **Apps → World Clock**, tap **+ Add**, set the UTC offset and tap
**Save**. Store up to three offsets. Adjust them manually for daylight saving time.

Open **Apps → Events** and tap a date, then **+ Add event**. Set the time, tap the title to type up to eight characters, then tap **Done → Save**. The watch stores up to 16 events, with up to three per date. Events stay on the watch and have no alerts. Use **Alarms** for reminders. [View the Events screens](https://github.com/DeeTech-Labs/Flint-IgniteSDK/blob/6581725c3258f1d7e7bf40a288f9e6d94903ec14/docs/en/SYSTEM-CALENDAR.md).

In **Ignite Hub → Installed applications**, click **Install Ignite**, select the `.ignit`
file and wait for confirmation. On the package card, use **Open** followed by the component
name. **Use as clock** is available for watch faces with the `clock` role. Select **Apply theme**
or **Use language** for a theme or language. Factory packages are protected.

Open **Permissions** to check the package and requested data before granting access.
Revoking access stops new readings and events. The app keeps any data it already received and saved.

Apps and background services start independently. Closing the app or Flare leaves the service
running on the watch. In **Diagnostics → Background services**, click **Allow execution…**
and confirm. Use **Start**, **Stop**, **Pause** and **Resume** to control the service.
**Revoke execution** withdraws permission to start it.

Automatic start is off by default. In addition to execution permission, click
**Allow automatic start permission…**, confirm and turn on **Start this service automatically**.
Package updates never grant new permissions automatically.

On the watch, open **Apps → Services** and select a service. Tap **Stop** to stop it
or **Revoke** to also withdraw permission to start it.
If touch input is unavailable, use Flare over USB.

## Settings and sensor readings

In Flare, open **My watch → Watch settings → Time and time zone**. Set the UTC offset and
click **Apply to watch** or turn on **Follow this computer’s time zone**. Click **Sync time**
and wait for confirmation. If the RTC reports a failure, the new time may already be in effect. The last confirmed sync time is preserved.

On Spark, open **Settings → Date & time**. Tap − or + to change the UTC
offset in 15-minute steps. Tap a row to switch between 12 and
24 hours, choose the date order or start the week on Monday or Sunday.
The Date row shows an example. Last sync at the bottom shows the date
of the last confirmed synchronization using the current UTC offset. A dash
means no confirmed date is available.

### Set the time manually

In **Settings → Date & time**, check the UTC offset first. For example,
choose UTC+03:00 for Moscow. Tap **Set manually** and enter the local date
and time. Tap a field and adjust it with − or +. Setting the time resets
the seconds to zero.

If the clock is unset, the editor shows a **Draft** starting at midnight
on January 1, 2026. Check every field before saving. Tap **Next** and review
the date, time and UTC offset. Spark uses that offset to convert local time
to UTC. Tap **Edit** to make changes. To confirm, wait for the confirmation
screen to appear, then tap **Set time** with a separate touch.

Spark saves the system time first, then writes it to the hardware clock (RTC).
If you see **Save failed** or **Draft not saved**, the previous time is still
in effect. Tap **Retry**. If you see **Time set** and **RTC unconfirmed**,
the system is already using the new time. The RTC may have accepted the
change even if the write returned an error or timed out. Check the time
after restarting Spark. You may see the old time or `--:--` if the RTC
provides no reliable reading. Set the time again if needed.

Setting the time manually preserves the instant of the last confirmed
Companion sync. The calendar date shown in **Last sync** depends on the
current UTC offset. If you have never synced, the dash remains.

### Language and display

Swipe right to return to Settings.
Tap **Language** to switch between English and Russian. Open **Display**
to change the screen timeout, seconds or animations. “Paused by profile”
means your power profile has temporarily paused animations. Your preference
is saved.

In **Settings → Display → Brightness**, switch Auto brightness off to set
the manual level. With Auto brightness on, use − or + under **Without
sensor data** to set the fallback level (50% by default). The watch saves
these two levels separately. Each tap changes the selected level by five
percentage points within the 5–100% range.
Current shows the level confirmed by the driver. For example, if you save
80%, Economy limits the display to 40%. A dash means the driver has
not confirmed the level.

Auto brightness requires an ambient light sensor. While the screen is off,
the watch pauses readings for automatic brightness. On wake it waits up to
one second for a fresh sample before using the fallback level. Diagnostics
and apps can request readings independently. Swipe right to return to Display.

The stock watch face and its preview use your time and date formats.
Changing the format through Companion updates an open Events list or editor
in place. The event date, draft title and selected time stay the same.
Installed watch faces follow their own designs.

Swipe down from the top of the watch face and tap **Use Economy**.
**Turn economy off** always returns to Balanced. In **Watch only**, tap
**Exit** for Balanced or **Economy** to go straight to Economy. Either
choice closes the panel.

With quick settings open, swipe left across the buttons below the brightness
slider. The Bluetooth line shows the current radio state. While advertising,
the watch is available for connections. The status changes when a device
connects, even before you confirm pairing. It cannot identify Flare.
A USB connection has no effect on this status.

When switching Bluetooth on or off, wait for the transition to finish.
If an error appears, check [Bluetooth diagnostics](../architecture/ble-lifecycle.md).
Without Bluetooth support, the status shows that the feature is unavailable.

- **Flashlight** fills the screen with white. Drag vertically to adjust the
  temporary brightness within the current profile limit. Tap to return.
  The saved brightness and timeout stay the same. If the screen turns off,
  PWR or a double tap wakes the watch on the clock face.
- **Lock** guards against accidental taps. Hold **Unlock** for two seconds
  and release when prompted. You can also press **PWR** briefly while the
  display is on. If the screen is off, first wake it with a double tap or
  a separate **PWR** press.

The profile configures manual brightness and buzzer mute. Without an external ambient
light sensor, enabling automatic brightness returns `not_supported`.
Battery voltage requires a connected battery and [monitoring enabled](../hardware/spark.md).
Charge percentage, charging status and remaining time
are unavailable. In **Diagnostics → Sensors**, select a source and click **Start diagnostics**.
Access is time limited and ends when the panel closes or the watch disconnects.
Application permissions are separate.

## Troubleshooting

No port: data cable, power, OS port, close competing terminal/monitor, select port again.
Incompatible build: align contract revisions/factory/packages; never erase to bypass it.
`not_supported`: absent configuration/backend; requests cannot enable hardware.
`source_unavailable`: configured missing/failed/stale source; inspect state/reason and wiring.
`permission_denied`: component declaration, confirmed grant, current package generation.
pending/not_ready: wait for initialization/conversion deadline; zero is not an absent sample.
Service start: execute grant, model support, energy policy, memory/fault reason; do not raise
limits blindly. Faulted services require explicit restart after fixing the cause.
UTC changes cannot repair monotonic deadlines.

If Bluetooth is off, turn it back on in **Settings → Bluetooth** on Spark. To enable it
from Flare, connect the watch over USB and open **My watch → Watch settings → Bluetooth availability**.
Starting Companion does not enable the radio automatically.

## Starting Spark in safe mode

1. Hold **PWR** and briefly press **RST**. You can also hold **PWR** while powering on.
2. When “Safe mode?” appears, release **PWR**.
3. Within five seconds of the prompt appearing, briefly press and release **PWR** again. Aim for a quarter of a second.

To cancel, release **PWR** and wait for normal startup. Releasing it once
or holding it continuously cannot confirm entry. The prompt uses English
and Russian at 10% brightness. Safe mode lasts until restart. Restart with
**PWR** released to boot normally.

## Recovery and firmware

When the watch is connected, open **My watch → Watch settings**, click
**Restore factory components** and confirm.
Core clears role selections and activates factory theme/locale/clock. This does not erase
storage, reinstall factory.bin, repair a corrupted volume or stop all background services;
stop services separately. If Core/factory/storage cannot start, this control may be unavailable.
Recovery rendering uses built-in glyphs independent of runtime framebuffer; no display leaves
logger output. Record symptom/revision/connection and use [support](../../../SUPPORT.md).

Flare has no firmware updater. Developers use [build/flash](building.md) with matching
factory.bin. Application-only OTA does not replace factory/partitions. Partition changes
require a separate backup/migration/recovery plan; sensor/service integration changed none.
Do not erase_flash for normal updates. Leave BOOT released for normal startup.
Holding BOOT during power-up enters download mode. Hardware durability/timing/power remain separate checks.
