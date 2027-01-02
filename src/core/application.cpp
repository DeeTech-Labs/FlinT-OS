#include "ble/ble_link.h"
#include "board/device_background.h"
#include "board/device_config.h"
#include "core/bridge.h"
#include "core/storage_volume.h"
#include "display/display.h"
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_littlefs.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hardware/battery_policy.h"
#include "hardware/peripherals.h"
#include "input/touch.h"
#include "sdkconfig.h"
#include "usb/usb_link.h"
#include <cstring>
#include <memory>
#include <unistd.h>

#define FLINT_DISPLAY_IDLE (FLINT_HAS_DISPLAY && FLINT_HAS_BACKLIGHT && FLINT_HAS_POWER_BUTTON)
#if FLINT_DISPLAY_IDLE
#include "display/idle.h"
#endif

#if CONFIG_BT_NIMBLE_ENABLED
static constexpr bool BleSupported = true;
#else
static constexpr bool BleSupported = false;
#endif
static std::unique_ptr<flint::Core> core;
#if FLINT_DISPLAY_IDLE
static flint::firmware::DisplayIdle displayIdle([] { return core->reducedMotion(); });
static bool pairingVisible{}, idleAvailable{};
static TouchMode inputMode = TouchMode::active;
static void syncDisplayInput() {
    const auto next = displayIdle.touchMode();
    if (inputMode == next)
        return;
    inputMode = next;
    if (inputMode == TouchMode::active)
        deviceSyncButtons();
#if FLINT_HAS_TOUCH
    touchSetMode(inputMode);
#endif
}
#endif
static TaskHandle_t coreTask{};
static uint64_t maxTickUs{}, maxFrameUs{};
struct Counters {
    uint64_t loops{}, usbWakes{}, timedWakes{}, bleWakes{}, txWakes{}, sessionWakes{}, requests{},
        requestErrors{}, maxRequestUs{}, maxSceneUs{}, maxTouchUs{};
    size_t internalFree{}, internalLargest{}, psramFree{}, psramLargest{};
};
static Counters counters;
static bool bootSnapshotReady{}, expectBleInitialization{};
static void captureMemoryBaseline() {
    if (bootSnapshotReady)
        return;
    const auto *state = bleLinkState();
    if (expectBleInitialization &&
        (!strcmp(state, "starting") || !strcmp(state, "host_starting") ||
            !strcmp(state, "synced") || !strcmp(state, "stopping")))
        return;
    counters.internalFree = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    counters.internalLargest =
        heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    counters.psramFree = heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    counters.psramLargest = heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    bootSnapshotReady = true;
}
static uint64_t nextSessionId = 1;
uint64_t coreNewSession() {
    return ++nextSessionId;
}

std::optional<flint::Frame> coreRequest(const flint::Frame &frame, flint::Session &session) {
    const auto start = esp_timer_get_time();
    auto reply = core->process(frame, session);
    ++counters.requests;
    if (reply && (reply->payload.size() < 2 || flint::u16(reply->payload.data())))
        ++counters.requestErrors;
#if FLINT_DISPLAY_IDLE
    else if (reply && frame.method == flint::Method::settings_set)
        displayIdle.settingsChanged();
#endif
    counters.maxRequestUs = std::max(counters.maxRequestUs, uint64_t(esp_timer_get_time() - start));
    return reply;
}
bool coreTakeReply(const flint::Session &session, flint::Frame &reply) {
    if (!core || !core->takeReply(session, reply))
        return false;
    if (reply.payload.size() < 2 || flint::u16(reply.payload.data()))
        ++counters.requestErrors;
    return true;
}
bool coreReplyReady(const flint::Session &session) {
    return core && core->replyReady(session);
}
void coreDisconnect(flint::Session &session) {
    if (core)
        core->disconnect(session);
}
uint64_t coreRuntimeGeneration() {
    return xTaskGetCurrentTaskHandle() == coreTask && core ? core->runtime().generation() : 0;
}
bool coreContinuesLauncherTouch(uint64_t previous, uint64_t at) {
    return xTaskGetCurrentTaskHandle() == coreTask && core &&
        core->continuesLauncherTouch(previous, at);
}
uint32_t coreApplicationReserve() {
    if (xTaskGetCurrentTaskHandle() != coreTask || !core ||
        core->runtime().state() == flint::State::empty)
        return 0;
    const auto &runtime = core->runtime();
    const auto used = runtime.logicUsed() + runtime.nativeHeapEstimate();
    const auto declared = runtime.manifest().budget.internal_bytes;
    return used < declared ? uint32_t(declared - used) : 0;
}
flint::Error corePostInput(flint::InputEvent event) {
    if (xTaskGetCurrentTaskHandle() != coreTask || !core)
        return flint::Error::invalid_state;
#if FLINT_DISPLAY_IDLE
    return displayIdle.postInput(*core, event);
#else
    return core->postInput(event);
#endif
}
void appSetup(bool trustReady) {
    expectBleInitialization = trustReady && BleSupported;
    coreTask = xTaskGetCurrentTaskHandle();
    deviceHardwareBegin();
#if FLINT_DISPLAY_IDLE
    const auto startupPower = deviceStartupPower();
#endif
    displayBegin();
#if FLINT_DISPLAY_IDLE
    const bool safeMode = flint::hardware::confirmSafeStart(
        startupPower, deviceStartupPower, displaySafeStartPrompt,
        [] { return uint64_t(esp_timer_get_time() / 1000); },
        [] { vTaskDelay(std::max<TickType_t>(1, pdMS_TO_TICKS(10))); }, displayOff);
    if (startupPower == flint::hardware::PowerSample::pressed)
        deviceSyncButtons();
#endif
    const bool factory = flint::firmware::mountStorageVolume("factory", "/factory", true);
    const bool storage = flint::firmware::mountStorageVolume("storage", "/storage", false);
    const bool usbReady = usbLinkBegin();
    flint::Platform platform;
#if FLINT_DISPLAY_IDLE
    platform.safe_mode = safeMode;
#endif
    platform.require_factory = true;
    platform.read_only_factory = true;
    platform.power_on = esp_reset_reason() == ESP_RST_POWERON;
    platform.system_ui = true;
    platform.pairing_prompt = [] {
        const auto prompt = bleLinkPairingPrompt();
#if FLINT_DISPLAY_IDLE
        pairingVisible = prompt.code >= 0 && prompt.code <= 999999;
#endif
        return prompt;
    };
    platform.present = [](const FlintRender::Scene &scene) {
#if FLINT_DISPLAY_IDLE
        if (!displayIdle.visible() ||
            displayIdle.waitForBrightness(*core, core->platform().monotonic())) {
            core->notifyFrameFailed();
            return;
        }
#endif
        const auto start = esp_timer_get_time();
        displayScene(*core, scene);
#if FLINT_DISPLAY_IDLE
        displayIdle.presented(core->platform().monotonic(), deviceCancelButtons);
#endif
        maxFrameUs = std::max(maxFrameUs, uint64_t(esp_timer_get_time() - start));
    };
    // esp_littlefs rejects rename/unlink while a VFS file descriptor is open.
    platform.rename_open_files = false;
    const auto *description = esp_app_get_description();
    const char *hex = "0123456789abcdef";
    for (auto byte : description->app_elf_sha256) {
        platform.build_id += hex[byte >> 4];
        platform.build_id += hex[byte & 15];
    }
    if (usbReady)
        platform.capabilities |= flint::CapUsb;
    if (trustReady && BleSupported) {
        platform.capabilities |= flint::CapBle | flint::CapBlePolicy;
        platform.ble_check = [](bool enabled) {
            return bleLinkCheckEnabled(enabled, coreApplicationReserve());
        };
        platform.ble_apply = bleLinkSetEnabled;
        platform.ble_link_state = bleLinkSnapshot;
    }
    // Stable profile limits determine package admissibility, never the current free heap.
    platform.memory = {
        48 * 1024, uint32_t(heap_caps_get_total_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)), 4096};
    platform.available_memory = [] {
        const auto budget = [](uint32_t caps, size_t reserve) {
            const auto free = heap_caps_get_free_size(caps);
            const auto largest = heap_caps_get_largest_free_block(caps);
            return uint32_t(std::min(free > reserve ? free - reserve : 0, largest));
        };
        // During asynchronous BLE initialization retain additional startup headroom.
        const auto startupReserve = !bootSnapshotReady && expectBleInitialization ? 32768 : 0;
        auto internal = budget(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT,
            CONFIG_FLINT_INTERNAL_MEMORY_RESERVE + startupReserve);
        return flint::MemoryBudget{std::min<uint32_t>(internal, 48 * 1024),
            budget(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT, CONFIG_FLINT_PSRAM_MEMORY_RESERVE), 4096};
    };
    platform.background = flint::board::Background;
#if FLINT_HAS_BACKGROUND
    platform.background_available_memory = [] {
        const auto caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
        const auto free = heap_caps_get_free_size(caps);
        const auto largest = heap_caps_get_largest_free_block(caps);
        const size_t bleStartupReserve = !bootSnapshotReady && expectBleInitialization ? 32768 : 0;
        const size_t reserve = CONFIG_FLINT_INTERNAL_MEMORY_RESERVE +
            flint::board::Background.foregroundReserveBytes + bleStartupReserve;
        const auto available = std::min(free > reserve ? free - reserve : 0, largest);
        return flint::MemoryBudget{
            uint32_t(std::min<size_t>(available, flint::board::Background.memoryBytes)), 0,
            flint::board::Background.instructionsPerWindow};
    };
#if FLINT_BATTERY_ENABLED
    platform.background_low_energy = deviceBackgroundLowEnergy;
#endif
#endif
    platform.diagnostics = [] {
        flint::Values values;
        values["internal_reserve_bytes"] = std::to_string(CONFIG_FLINT_INTERNAL_MEMORY_RESERVE);
        values["psram_reserve_bytes"] = std::to_string(CONFIG_FLINT_PSRAM_MEMORY_RESERVE);
        values["internal_free_bytes"] =
            std::to_string(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
        values["internal_largest_bytes"] =
            std::to_string(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
        values["internal_minimum_bytes"] =
            std::to_string(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
        values["psram_free_bytes"] =
            std::to_string(heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        values["psram_largest_bytes"] =
            std::to_string(heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        values["psram_minimum_bytes"] =
            std::to_string(heap_caps_get_minimum_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        values["main_stack_watermark_bytes"] = std::to_string(uxTaskGetStackHighWaterMark(nullptr));
        values["max_tick_us"] = std::to_string(maxTickUs);
        values["max_frame_us"] = std::to_string(maxFrameUs);
        values["max_scene_us"] = std::to_string(counters.maxSceneUs);
        values["max_request_us"] = std::to_string(counters.maxRequestUs);
        values["requests"] = std::to_string(counters.requests);
        values["request_errors"] = std::to_string(counters.requestErrors);
        values["loop_count"] = std::to_string(counters.loops);
        values["usb_rx_wakes"] = std::to_string(counters.usbWakes);
        values["usb_read_empty_wakes"] = std::to_string(counters.timedWakes);
        values["ble_wakes"] = std::to_string(counters.bleWakes);
        values["usb_tx_wakes"] = std::to_string(counters.txWakes);
        values["usb_session_wakes"] = std::to_string(counters.sessionWakes);
        usbLinkDiagnostics(values);
        values["boot_internal_free_bytes"] = std::to_string(counters.internalFree);
        values["boot_snapshot_ready"] = bootSnapshotReady ? "1" : "0";
        values["ble_state"] = bleLinkState();
        values["boot_internal_largest_bytes"] = std::to_string(counters.internalLargest);
        values["boot_psram_free_bytes"] = std::to_string(counters.psramFree);
        values["boot_psram_largest_bytes"] = std::to_string(counters.psramLargest);
        displayDiagnostics(values);
#if FLINT_DISPLAY_IDLE
        values["display_idle_ready"] = idleAvailable ? "1" : "0";
#endif
        deviceHardwareDiagnostics(values);
        bleLinkDiagnostics(values);
        values["touch_ready"] = touchReady() ? "1" : "0";
#if FLINT_HAS_TOUCH
        const auto touch = touchQueueStats();
        values["touch_max_us"] = std::to_string(counters.maxTouchUs);
        values["touch_coalesced"] = std::to_string(touch.coalesced);
        values["touch_overflows"] = std::to_string(touch.overflows);
#endif
        return values;
    };
#if FLINT_BATTERY_ENABLED
    platform.power = devicePowerStatus;
#endif
    platform.sensors = deviceSensorBackend();
#if FLINT_HAS_RTC
    platform.rtc_read = deviceRtcReadEpoch;
    platform.rtc_wakes_core = true;
    platform.rtc_set = deviceRtcRequest;
    platform.rtc_result = deviceRtcResult;
#endif
#if FLINT_HAS_BUZZER
    platform.beep = [](unsigned frequency, unsigned duration) {
        const auto error = deviceTone(frequency, duration);
        return error == ESP_OK             ? flint::Error::ok
            : error == ESP_ERR_INVALID_ARG ? flint::Error::invalid_argument
                                           : flint::Error::source_unavailable;
    };
    platform.mute_apply = [](bool muted) {
        const auto error = deviceSetMuted(muted);
        return error == ESP_OK ? flint::Error::ok : flint::Error::source_unavailable;
    };
#endif
#if FLINT_HAS_BACKLIGHT && FLINT_HAS_DISPLAY
    platform.brightness_apply = displayBrightness;
#elif FLINT_HAS_BACKLIGHT
    platform.brightness_apply = [](unsigned percent) {
        const auto error = deviceBacklight(percent);
        return error == ESP_OK             ? flint::Error::ok
            : error == ESP_ERR_INVALID_ARG ? flint::Error::invalid_argument
                                           : flint::Error::source_unavailable;
    };
#endif
    platform.monotonic = [] { return uint64_t(esp_timer_get_time() / 1000); };
    platform.microseconds = [] { return uint64_t(esp_timer_get_time()); };
    platform.free_storage = [] {
        size_t total = 0, used = 0;
        return esp_littlefs_info("storage", &total, &used) == ESP_OK && used <= total
            ? uint64_t(total - used)
            : 0;
    };
    platform.pairing = [](std::string_view action) {
        if (action.find('\0') != std::string_view::npos)
            return flint::Bytes{};
        char buffer[768];
        std::string text(action);
        if (!bleLinkPairingCommand(text.c_str(), buffer, sizeof(buffer)))
            return flint::Bytes{};
        return flint::Bytes(buffer, buffer + strlen(buffer));
    };
    core = std::make_unique<flint::Core>("/storage/packages", "/factory", platform);
    const bool started = storage && factory && core->begin() == flint::Error::ok;
    if (!started)
        displayRecovery("Storage or factory packages unavailable");
#if FLINT_DISPLAY_IDLE
    idleAvailable = started && devicePowerWakeReady();
#endif
    touchBegin();
    bleLinkMaintain();
    captureMemoryBaseline();
    coreWake(CoreWakeWork);
}
void coreWake(uint32_t reason) {
    if (coreTask)
        xTaskNotify(coreTask, reason, eSetBits);
}
bool coreTakeCompanionEvent(const flint::Session &session, flint::Frame &event) {
    return core && core->takeCompanionEvent(session, event);
}
uint64_t coreCompanionNextWake(const flint::Session &session) {
    return core ? core->companionNextWake(session) : UINT64_MAX;
}
#if FLINT_HAS_TOUCH
static bool inputPending() {
#if FLINT_DISPLAY_IDLE
    if (!displayIdle.visible())
        return true;
#endif
    // Peek without consuming wake bits, including those arriving during validation.
    return ulTaskNotifyValueClear(nullptr, 0) || touchBusy();
}
#endif
void appLoop() {
    const auto at = core->platform().monotonic();
#if FLINT_DISPLAY_IDLE
    const auto coreDeadline =
        std::min(core->nextWake(displayIdle.schedulingState()), displayIdle.nextWake());
#else
    const auto coreDeadline = core->nextWake();
#endif
    const auto deadline = std::min({coreDeadline, bleLinkNextWake(), usbLinkNextWake(),
        touchNextWake(), deviceHardwareNextWake()});
#if FLINT_HAS_TOUCH
    // One preparation per idle pass. The preview needs a longer window than one icon.
    constexpr uint64_t iconIdleMs = 32, previewIdleMs = 64;
    const auto idleMs = deadline > at ? deadline - at : 0;
    if (bootSnapshotReady && maxFrameUs && idleMs >= iconIdleMs && !inputPending() &&
        (core->prewarmLauncherIcon() ||
            (idleMs >= previewIdleMs && core->prewarmLauncherPreview(inputPending)))) {
        vTaskDelay(1);
        return;
    }
#endif
    TickType_t waitTicks = portMAX_DELAY;
    if (deadline != UINT64_MAX) {
        const auto delay = deadline <= at ? 0 : deadline - at;
        waitTicks = TickType_t(std::min<uint64_t>(
            (delay + portTICK_PERIOD_MS - 1) / portTICK_PERIOD_MS, portMAX_DELAY - 1));
    }
    uint32_t reason = 0;
    xTaskNotifyWait(0, UINT32_MAX, &reason, waitTicks);
    ++counters.loops;
    if (reason & CoreWakeUsbRx)
        ++counters.usbWakes;
    if (reason & CoreWakeUsbTx)
        ++counters.txWakes;
    if (reason & CoreWakeUsbSession)
        ++counters.sessionWakes;
    if (reason & CoreWakeBle)
        ++counters.bleWakes;
    if (!reason)
        ++counters.timedWakes;
    usbLinkMaintain();
    bleLinkMaintain();
    if (reason & CoreWakeTouch)
        touchInterrupt();
#if FLINT_HAS_TOUCH
    const auto touchStart = esp_timer_get_time();
    touchMaintain();
    counters.maxTouchUs =
        std::max(counters.maxTouchUs, uint64_t(esp_timer_get_time() - touchStart));
#endif
    if (reason & CoreWakeButtons)
        deviceButtonsInterrupt();
    deviceHardwareMaintain();
    captureMemoryBaseline();
    const auto tickStart = esp_timer_get_time();
    const bool dirty = core->tick();
    maxTickUs = std::max(maxTickUs, uint64_t(esp_timer_get_time() - tickStart));
#if FLINT_HAS_TOUCH
    touchPublishGeneration();
#endif
#if FLINT_DISPLAY_IDLE
    bool busy = deviceButtonsBusy();
#if FLINT_HAS_TOUCH
    busy |= touchBusy();
    if (inputMode == TouchMode::wakeOnly && touchTakeDoubleTap())
        displayIdle.doubleTap();
#endif
    const bool render = displayIdle.render(dirty, core->platform().monotonic(),
        core->screenTimeoutSeconds(), idleAvailable, busy, pairingVisible || core->alarmRinging(),
        core.get());
    syncDisplayInput();
#else
    const bool render = dirty;
#endif
    if (render) {
        const auto frameStart = esp_timer_get_time();
        FlintRender::Scene scene;
        const auto sceneStart = esp_timer_get_time();
        const auto error = core->scene(scene);
        counters.maxSceneUs =
            std::max(counters.maxSceneUs, uint64_t(esp_timer_get_time() - sceneStart));
#if FLINT_DISPLAY_IDLE
        if (displayIdle.waitForBrightness(*core, core->platform().monotonic())) {
            core->notifyFrameFailed();
            syncDisplayInput();
            return;
        }
#endif
        if (error == flint::Error::ok) {
            displayScene(*core, scene);
        } else {
            core->notifyFrameFailed();
#if FLINT_HAS_DISPLAY
            if (!displayInRecovery() || !displayVisible())
                displayRecovery("Scene unavailable");
#endif
        }
#if FLINT_DISPLAY_IDLE
        displayIdle.presented(core->platform().monotonic(), deviceCancelButtons);
        syncDisplayInput();
#endif
        maxFrameUs = std::max(maxFrameUs, uint64_t(esp_timer_get_time() - frameStart));
    }
    // Sustained work must still let lower-priority tasks run.
    if (reason || !waitTicks)
        vTaskDelay(1);
}
