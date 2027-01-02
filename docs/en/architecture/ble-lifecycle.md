[Русский оригинал](../../ru/architecture/ble-lifecycle.md)

# BLE lifecycle

Persistent `ble_enabled` controls the radio independently of Companion consent. An absent value migrates to `1`; `0` disables advertising and connections. On Spark, re-enable Bluetooth from Settings on the touchscreen or over USB. Bond keys in NVS are not erased. Settings ACK confirms acceptance of persistent policy; `ble_state`, `ble_transition_active`, and `ble_lifecycle_error` describe the hardware transition.

The Core owner manages intent and session termination. Start/stop uses a temporary `ble_policy` task with a 4096-byte stack because vendor `nimble_port_stop` waits for the host task without a bounded timeout. This task cannot access Core/PackageManager. After the host leaves `nimble_port_run`, the worker deletes it through `nimble_port_freertos_deinit`, then deinitializes host/controller and frees the RX queue. No extra task remains after transition and no idle polling is added. Transition failures are diagnostic and are not retried indefinitely.

Each new start checks current internal free/largest against reserves; `CONFIG_FLINT_BLE_START_MEMORY_REQUIREMENT` defaults to 64 KiB beyond the common reserve. Repeated intents coalesce. Disabling invalidates the queue, callbacks and session generation. The BLE settings reply may finish before stop, with a two-second grace bound. Host/worker watermark retains the minimum across start/stop cycles.

If the connection drops during the reply grace period and you turn Bluetooth back on before the stack starts stopping, Spark schedules the skipped advertising attempt once on the NimBLE host queue. Turning Bluetooth off again cancels the attempt. After a failed start, switching Bluetooth off clears the error when the stack is uninitialized. Shutdown failures remain visible.

If GATT setup fails and `nimble_port_deinit()` also fails, part of the stack may still be active. Diagnostics retain `gatt_failed` in `ble_state` and the cleanup error code in `ble_lifecycle_error`. Spark rejects requests to turn Bluetooth on or off until restart. Save diagnostics over USB and restart the watch before trying again.
