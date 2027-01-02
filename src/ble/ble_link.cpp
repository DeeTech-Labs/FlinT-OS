#include "ble/ble_link.h"
#include "ble/link_recovery.h"
#include "ble/peer_address.h"
#include "sdkconfig.h"
#if CONFIG_BT_NIMBLE_ENABLED
#if CONFIG_BT_NIMBLE_MAX_BONDS < 1
#error                                                                                             \
    "FlinT BLE requires CONFIG_BT_NIMBLE_MAX_BONDS >= 1 for NimBLE security capacity checks, for persistent authenticated pairing"
#endif
#include "core/bridge.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "host/ble_hs.h"
#include "host/ble_sm.h"
#include "host/ble_store.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "nvs_flash.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"
#include "store/config/ble_store_config.h"
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <flint/protocol.h>

// ESP-IDF exports this initializer but omits its declaration from the public header.
extern "C" void ble_store_config_init(void);

// Canonical UUIDs: e7f1000{1,2,3}-7a1e-4b5c-9d2f-46544c494e54
static const ble_uuid128_t serviceUuid = BLE_UUID128_INIT(
    0x54, 0x4e, 0x49, 0x4c, 0x54, 0x46, 0x2f, 0x9d, 0x5c, 0x4b, 0x1e, 0x7a, 1, 0, 0xf1, 0xe7);
static const ble_uuid128_t rxUuid = BLE_UUID128_INIT(
    0x54, 0x4e, 0x49, 0x4c, 0x54, 0x46, 0x2f, 0x9d, 0x5c, 0x4b, 0x1e, 0x7a, 2, 0, 0xf1, 0xe7);
static const ble_uuid128_t txUuid = BLE_UUID128_INIT(
    0x54, 0x4e, 0x49, 0x4c, 0x54, 0x46, 0x2f, 0x9d, 0x5c, 0x4b, 0x1e, 0x7a, 3, 0, 0xf1, 0xe7);
namespace {
struct Request {
    uint8_t bytes[flint::MaxPayload];
    flint::Method method;
    uint32_t id;
    uint16_t size;
    uint16_t connection;
    uint32_t generation;
};
std::atomic<const char *> state{"disabled"};
std::atomic<bool> hostReset{false};
flint::ble::LinkRecovery recovery;
ble_npl_event resumeAdvertising{};
std::atomic<bool> desired{false}, initialized{false}, workerBusy{false}, stopping{false};
std::atomic<TaskHandle_t> workerHandle{nullptr};
std::atomic<int> lifecycleError{0};
bool transitionAttempted{};
uint64_t shutdownAfter{};
std::atomic<int> lastDisconnectReason{0};
std::atomic<int> lastEncryptionStatus{-1};
QueueHandle_t requests;
flint::FrameParser parser;
flint::Session session;
std::atomic<uint16_t> connection{BLE_HS_CONN_HANDLE_NONE};
std::atomic<uint32_t> generation{0};
std::atomic<bool> subscribed{false};
std::atomic<uint32_t> rxBytes{0}, txBytes{0}, queueOverflows{0}, txErrors{0};
std::atomic<TaskHandle_t> hostHandle{nullptr};
std::atomic<uint32_t> hostStackWatermark{0}, workerStackWatermark{0}, queuePeak{0};
void captureHostStack() {
    if (hostHandle.load() == xTaskGetCurrentTaskHandle()) {
        const auto watermark = uxTaskGetStackHighWaterMark(nullptr);
        const auto previous = hostStackWatermark.load();
        if (!previous || watermark < previous)
            hostStackWatermark = watermark;
    }
}
std::atomic<uint32_t> pairingStarted{0};
std::atomic<bool> pairingOpen{false};
std::atomic<int> pendingCode{-1};
std::array<std::atomic<uint8_t>, 6> pendingPeer{};
std::atomic<uint8_t> pendingPeerType{};
std::atomic<uint32_t> pendingPromptVersion{};
std::atomic<uint16_t> pendingConnection{BLE_HS_CONN_HANDLE_NONE};
uint32_t nowMs() {
    return xTaskGetTickCount() * portTICK_PERIOD_MS;
}
bool windowOpen() {
    return pairingOpen && uint32_t(nowMs() - pairingStarted.load()) < 60000;
}
bool trusted(uint16_t handle) {
    ble_gap_conn_desc desc{};
    return !ble_gap_conn_find(handle, &desc) && desc.sec_state.encrypted &&
        desc.sec_state.authenticated && desc.sec_state.bonded;
}
uint16_t txHandle;
uint8_t addressType;
flint::Bytes response;
size_t offset = 0;
uint32_t responseGeneration = 0;
uint64_t retryAt = UINT64_MAX;
std::atomic<bool> inFlight{false};
void advertise();
int gapEvent(ble_gap_event *event, void *) {
    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (event->connect.status == 0) {
            ++generation;
            recovery.cancel();
            connection = event->connect.conn_handle;
            state = "connected";
            parser.reset();
            lastEncryptionStatus = -2;
            const int securityError = ble_gap_security_initiate(event->connect.conn_handle);
            if (securityError && securityError != BLE_HS_EALREADY) {
                lastEncryptionStatus = securityError;
                ESP_LOGE("ble", "security initiation failed: %d", securityError);
            }
        } else
            advertise();
        coreWake(CoreWakeBle);
        break;
    case BLE_GAP_EVENT_DISCONNECT:
        lastDisconnectReason = event->disconnect.reason;
        ESP_LOGW("ble", "disconnected reason=%d", event->disconnect.reason);
        connection = BLE_HS_CONN_HANDLE_NONE;
        ++generation;
        subscribed = false;
        pendingCode = -1;
        pendingConnection = BLE_HS_CONN_HANDLE_NONE;
        parser.reset();
        advertise();
        coreWake(CoreWakeBle);
        break;
    case BLE_GAP_EVENT_SUBSCRIBE:
        if (event->subscribe.attr_handle == txHandle)
            subscribed = event->subscribe.cur_indicate;
        coreWake(CoreWakeBle);
        break;
    case BLE_GAP_EVENT_PASSKEY_ACTION:
        if (event->passkey.params.action == BLE_SM_IOACT_NUMCMP && windowOpen()) {
            ble_gap_conn_desc desc{};
            if (ble_gap_conn_find(event->passkey.conn_handle, &desc))
                return BLE_HS_ENOTCONN;
            ++pendingPromptVersion;
            for (unsigned i = 0; i < pendingPeer.size(); ++i)
                pendingPeer[i] = desc.peer_id_addr.val[i];
            pendingPeerType = desc.peer_id_addr.type;
            pendingConnection = event->passkey.conn_handle;
            pendingCode = event->passkey.params.numcmp;
            ++pendingPromptVersion;
            coreWake(CoreWakeBle);
            ESP_LOGI("ble", "Numeric comparison pending; confirm in Flare");
        } else {
            ble_sm_io io{};
            io.action = event->passkey.params.action;
            io.numcmp_accept = 0;
            ble_sm_inject_io(event->passkey.conn_handle, &io);
            ble_gap_terminate(event->passkey.conn_handle, BLE_ERR_REM_USER_CONN_TERM);
        }
        break;
    case BLE_GAP_EVENT_ENC_CHANGE:
        lastEncryptionStatus = event->enc_change.status;
        ESP_LOGW("ble", "encryption status=%d", event->enc_change.status);
        if (!event->enc_change.status && trusted(event->enc_change.conn_handle))
            pairingOpen = false;
        else if (!event->enc_change.status)
            ble_gap_terminate(event->enc_change.conn_handle, BLE_ERR_REM_USER_CONN_TERM);
        coreWake(CoreWakeBle);
        break;
    case BLE_GAP_EVENT_NOTIFY_TX:
        if (event->notify_tx.attr_handle == txHandle && event->notify_tx.indication &&
            event->notify_tx.status != 0) {
            if (event->notify_tx.status != BLE_HS_EDONE) {
                ++txErrors;
                ESP_LOGE("ble", "indication failed: %d", event->notify_tx.status);
                ble_gap_terminate(event->notify_tx.conn_handle, BLE_ERR_REM_USER_CONN_TERM);
            }
            inFlight = false;
            coreWake(CoreWakeBle);
        }
        break;
    case BLE_GAP_EVENT_ADV_COMPLETE:
        advertise();
        break;
    default:
        break;
    }
    captureHostStack();
    return 0;
}
void advertise() {
    if (!recovery.beginAdvertising(desired.load(), stopping.load())) {
        coreWake(CoreWakeBle);
        return;
    }
    ble_hs_adv_fields fields{};
    fields.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    fields.uuids128 = const_cast<ble_uuid128_t *>(&serviceUuid);
    fields.num_uuids128 = 1;
    fields.uuids128_is_complete = 1;
    const int fieldsError = ble_gap_adv_set_fields(&fields);
    if (fieldsError) {
        state = "advertisement_fields_failed";
        coreWake(CoreWakeBle);
        ESP_LOGE("ble", "advertisement fields failed: %d", fieldsError);
        return;
    }
    ble_hs_adv_fields scan{};
    scan.name = reinterpret_cast<const uint8_t *>("FlinT Spark");
    scan.name_len = strlen("FlinT Spark");
    scan.name_is_complete = 1;
    const int scanError = ble_gap_adv_rsp_set_fields(&scan);
    if (scanError) {
        state = "scan_response_failed";
        coreWake(CoreWakeBle);
        ESP_LOGE("ble", "scan response failed: %d", scanError);
        return;
    }
    ble_gap_adv_params params{};
    params.conn_mode = BLE_GAP_CONN_MODE_UND;
    params.disc_mode = BLE_GAP_DISC_MODE_GEN;
    params.itvl_min = 800;
    params.itvl_max = 1200;
    const int error =
        ble_gap_adv_start(addressType, nullptr, BLE_HS_FOREVER, &params, gapEvent, nullptr);
    if (error) {
        state = "advertising_start_failed";
        ESP_LOGE("ble", "advertising start failed: %d", error);
    } else {
        state = "advertising";
        ESP_LOGW("ble", "advertising FlinT Spark, address type=%u", addressType);
    }
    coreWake(CoreWakeBle);
}
void synced() {
    state = "synced";
    hostReset = false;
    const int addressError = ble_hs_util_ensure_addr(0);
    if (addressError) {
        state = "address_failed";
        ESP_LOGE("ble", "address setup failed: %d", addressError);
        coreWake(CoreWakeBle);
        return;
    }
    const int inferError = ble_hs_id_infer_auto(0, &addressType);
    if (inferError) {
        state = "address_selection_failed";
        ESP_LOGE("ble", "address selection failed: %d", inferError);
        coreWake(CoreWakeBle);
        return;
    }
    advertise();
}
int access(uint16_t handle, uint16_t, ble_gatt_access_ctxt *ctxt, void *) {
    if (stopping || !desired)
        return BLE_ATT_ERR_UNLIKELY;
    if (ctxt->op != BLE_GATT_ACCESS_OP_WRITE_CHR)
        return BLE_ATT_ERR_WRITE_NOT_PERMITTED;
    if (!trusted(handle))
        return BLE_ATT_ERR_INSUFFICIENT_AUTHEN;
    if (!subscribed)
        return BLE_ATT_ERR_INSUFFICIENT_RES;
    char bytes[32];
    uint16_t length = 0;
    if (ble_hs_mbuf_to_flat(ctxt->om, bytes, sizeof(bytes), &length))
        return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
    if (!length || length > 20)
        return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
    rxBytes += length;
    bool accepted = true;
    parser.feed({reinterpret_cast<const uint8_t *>(bytes), length}, [&](flint::Frame frame) {
        static Request request{};
        if (frame.reply || !frame.id) {
            accepted = false;
            return;
        }
        request.size = frame.payload.size();
        request.method = frame.method;
        request.id = frame.id;
        request.connection = handle;
        request.generation = generation.load();
        std::copy(frame.payload.begin(), frame.payload.end(), request.bytes);
        if (xQueueSend(requests, &request, 0) != pdTRUE) {
            ++queueOverflows;
            accepted = false;
        } else
            queuePeak = 1;
        coreWake(CoreWakeBle);
    });
    if (!accepted)
        return BLE_ATT_ERR_INSUFFICIENT_RES;
    captureHostStack();
    return 0;
}
ble_gatt_chr_def characteristics[3]{};
ble_gatt_svc_def services[2]{};
void hostTask(void *) {
    hostHandle = xTaskGetCurrentTaskHandle();
    captureHostStack();
    nimble_port_run();
    captureHostStack();
    hostHandle = nullptr;
    // The lifecycle worker deletes the suspended host via the vendor API after stop().
    if (const auto worker = workerHandle.load())
        xTaskNotifyGive(worker);
    vTaskSuspend(nullptr);
}
} // namespace
static flint::ble::LinkSnapshot linkFacts() {
    return {
        // synced() publishes its new state before lifting the reset guard.
        .hostReset = hostReset.load(),
        .state = state.load(),
        .desired = desired.load(),
        .initialized = initialized.load(),
        .stopRequested = stopping.load() && workerBusy.load(),
        .lifecycleFailed = lifecycleError.load() != 0,
        .hasHandle = connection.load() != BLE_HS_CONN_HANDLE_NONE,
    };
}
flint::BleLinkState bleLinkSnapshot() {
    return linkFacts().status();
}
const char *bleLinkState() {
    return state.load();
}
int bleLinkLastDisconnectReason() {
    return lastDisconnectReason.load();
}
int bleLinkLastEncryptionStatus() {
    return lastEncryptionStatus.load();
}
static void startStack() {
    hostReset = false;
    state = "starting";
    // Do not erase NVS automatically: it may contain other product data.
    if (nvs_flash_init() != ESP_OK) {
        state = "nvs_failed";
        ESP_LOGE("ble", "NVS unavailable");
        return;
    }
    requests = xQueueCreate(1, sizeof(Request));
    if (!requests) {
        state = "queue_failed";
        return;
    }
    const auto initError = nimble_port_init();
    if (initError != ESP_OK) {
        state = "initialization_failed";
        ESP_LOGE("ble", "NimBLE initialization failed: %s", esp_err_to_name(initError));
        vQueueDelete(requests);
        requests = nullptr;
        return;
    }
    initialized = true;
    ble_svc_gap_init();
    ble_svc_gatt_init();
    ble_svc_gap_device_name_set("FlinT Spark");
    characteristics[0].uuid = &rxUuid.u;
    characteristics[0].access_cb = access;
    characteristics[0].flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_ENC;
    characteristics[1].uuid = &txUuid.u;
    // NimBLE requires an access callback even for an indication-only value.
    characteristics[1].access_cb = access;
    characteristics[1].flags = BLE_GATT_CHR_F_INDICATE | BLE_GATT_CHR_F_NOTIFY_INDICATE_ENC;
    characteristics[1].val_handle = &txHandle;
    services[0].type = BLE_GATT_SVC_TYPE_PRIMARY;
    services[0].uuid = &serviceUuid.u;
    services[0].characteristics = characteristics;
    const int countError = ble_gatts_count_cfg(services);
    const int serviceError = countError ? 0 : ble_gatts_add_svcs(services);
    if (countError || serviceError) {
        state = "gatt_failed";
        ESP_LOGE("ble", "GATT setup failed: count=%d services=%d", countError, serviceError);
        const auto cleanupError = nimble_port_deinit();
        recovery.finishGattRollback(cleanupError, initialized, lifecycleError);
        if (cleanupError != ESP_OK)
            ESP_LOGE("ble", "GATT rollback failed: %s", esp_err_to_name(cleanupError));
        vQueueDelete(requests);
        requests = nullptr;
        return;
    }
    // Serial temporarily emulates the watch confirmation button.
    ble_hs_cfg.sm_io_cap = BLE_HS_IO_DISPLAY_YESNO;
    ble_hs_cfg.sm_sc = 1;
    ble_hs_cfg.sm_bonding = 1;
    ble_hs_cfg.sm_mitm = 1;
    ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.reset_cb = [](int) {
        // Invalidate the displayed link until re-sync even if GAP did not report disconnect.
        recovery.cancel();
        hostReset = true;
        coreWake(CoreWakeBle);
    };
    ble_hs_cfg.sync_cb = synced;
    // The security manager probes the key store even when bonding is disabled.
    // Without callbacks it receives ENOTSUP instead of ENOENT and aborts pairing.
    ble_store_config_init();

    // Run the retry on the same host queue as GAP events and address selection.
    ble_npl_event_init(
        &resumeAdvertising,
        [](ble_npl_event *) {
            if (recovery.takeQueued() && !hostReset && connection == BLE_HS_CONN_HANDLE_NONE)
                advertise();
        },
        nullptr);
    state = "host_starting";
    nimble_port_freertos_init(hostTask);
}
namespace {
void lifecycleTask(void *argument) {
    workerHandle = xTaskGetCurrentTaskHandle();
    if (argument) {
        startStack();
    } else {
        // Both calls may wait on vendor host work. Only this temporary hardware task blocks.
        lifecycleError = nimble_port_stop();
        if (!lifecycleError) {
            ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
            nimble_port_freertos_deinit();
            ble_npl_event_deinit(&resumeAdvertising);
            lifecycleError = nimble_port_deinit();
            if (!lifecycleError) {
                initialized = false;
                if (requests) {
                    vQueueDelete(requests);
                    requests = nullptr;
                }
                parser.reset();
                connection = BLE_HS_CONN_HANDLE_NONE;
                state = "disabled";
            } else
                state = "deinitialization_failed";
        } else
            state = "stop_failed";
    }
    const auto watermark = uxTaskGetStackHighWaterMark(nullptr);
    const auto previous = workerStackWatermark.load();
    if (!previous || watermark < previous)
        workerStackWatermark = watermark;
    workerHandle = nullptr;
    workerBusy = false;
    coreWake(CoreWakeBle);
    vTaskDelete(nullptr);
}
void startTransition(bool enabled) {
    transitionAttempted = true;
    workerBusy = true;
    state = enabled ? "starting" : "stopping";
    stopping = !enabled;
    recovery.cancel();
    lifecycleError = 0;
    if (xTaskCreate(lifecycleTask, "ble_policy", 4096,
            enabled ? reinterpret_cast<void *>(1) : nullptr, tskIDLE_PRIORITY + 1,
            nullptr) != pdPASS) {
        workerBusy = false;
        state = "worker_failed";
        lifecycleError = ESP_ERR_NO_MEM;
        coreWake(CoreWakeBle);
    }
}
} // namespace
flint::Error bleLinkCheckEnabled(bool enabled, uint32_t applicationReserve) {
    if (recovery.blocked())
        return flint::Error::invalid_state;
    if (!enabled || initialized || workerBusy)
        return flint::Error::ok;
    const auto free = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    const auto largest = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    return free >= CONFIG_FLINT_INTERNAL_MEMORY_RESERVE +
                    CONFIG_FLINT_BLE_START_MEMORY_REQUIREMENT + applicationReserve &&
            largest >= 16 * 1024
        ? flint::Error::ok
        : flint::Error::resource_exhausted;
}
void bleLinkSetEnabled(bool enabled) {
    desired = enabled;
    transitionAttempted = false;
    shutdownAfter = uint64_t(esp_timer_get_time() / 1000) + 2000;
    coreWake(CoreWakeBle);
}
void bleLinkBegin() {
    bleLinkSetEnabled(true);
}
flint::Platform::PairingPrompt bleLinkPairingPrompt() {
    flint::Platform::PairingPrompt prompt;
    if (!windowOpen())
        return prompt;
    const auto version = pendingPromptVersion.load();
    if (version & 1)
        return prompt;
    prompt.code = pendingCode.load();
    for (unsigned i = 0; i < prompt.address.size(); ++i)
        prompt.address[i] = pendingPeer[i].load();
    prompt.address_type = pendingPeerType.load();
    if (prompt.code != pendingCode.load() || version != pendingPromptVersion.load())
        prompt.code = -1;
    return prompt;
}
bool bleLinkPairingCommand(const char *payload, char *json, size_t capacity) {
    if (workerBusy || stopping || !desired || !requests)
        return false;
    if (!strcmp(payload, "open")) {
        pairingStarted = nowMs();
        pairingOpen = true;
    } else if (!strncmp(payload, "confirm=", 8)) {
        const char *digits = payload + 8;
        if (strlen(digits) != 6)
            return false;
        int code = 0;
        for (int i = 0; i < 6; ++i) {
            if (digits[i] < '0' || digits[i] > '9')
                return false;
            code = code * 10 + digits[i] - '0';
        }
        const auto handle = pendingConnection.load();
        if (!windowOpen() || pendingCode < 0 || code != pendingCode || handle != connection)
            return false;
        pendingCode = -1;
        pendingConnection = BLE_HS_CONN_HANDLE_NONE;
        ble_sm_io io{};
        io.action = BLE_SM_IOACT_NUMCMP;
        io.numcmp_accept = 1;
        if (ble_sm_inject_io(handle, &io))
            return false;
    } else if (!strcmp(payload, "reject")) {
        pairingOpen = false;
        pendingCode = -1;
        const auto handle = pendingConnection.exchange(BLE_HS_CONN_HANDLE_NONE);
        if (handle != BLE_HS_CONN_HANDLE_NONE) {
            ble_sm_io io{};
            io.action = BLE_SM_IOACT_NUMCMP;
            io.numcmp_accept = 0;
            ble_sm_inject_io(handle, &io);
        }
    } else if (!strncmp(payload, "revoke=", 7)) {
        flint::ble::PeerAddress parsed;
        if (!flint::ble::parsePeerAddress(payload + 7, parsed))
            return false;
        ble_addr_t peer{};
        peer.type = parsed.type;
        std::copy(parsed.bytes.begin(), parsed.bytes.end(), peer.val);
        // Invalidate queued work before ending the connection and revoking keys.
        subscribed = false;
        ++generation;
        const auto handle = connection.load();
        if (handle != BLE_HS_CONN_HANDLE_NONE)
            ble_gap_terminate(handle, BLE_ERR_REM_USER_CONN_TERM);
        if (ble_store_util_delete_peer(&peer))
            return false;
    } else if (*payload && strcmp(payload, "status"))
        return false;
    ble_addr_t peers[CONFIG_BT_NIMBLE_MAX_BONDS];
    int count = 0;
    if (ble_store_util_bonded_peers(peers, &count, CONFIG_BT_NIMBLE_MAX_BONDS))
        return false;
    const int written = snprintf(
        json, capacity, "open=%d;code=%d;peers=%d", int(windowOpen()), pendingCode.load(), count);
    return written >= 0 && size_t(written) < capacity;
}
void bleLinkMaintain() {
    if (workerBusy || recovery.blocked())
        return;
    if (!transitionAttempted && (!desired || recovery.deferred())) {
        using Action = flint::ble::LinkRecovery::Action;
        const auto action = recovery.reconcile(linkFacts());
        if (action == Action::clearStartFailure) {
            lifecycleError = 0;
            state = "disabled";
            transitionAttempted = true;
        } else if (action == Action::queueAdvertising) {
            ble_npl_eventq_put(nimble_port_get_dflt_eventq(), &resumeAdvertising);
        }
    }
    if (!transitionAttempted && desired != initialized) {
        if (!desired && connection != BLE_HS_CONN_HANDLE_NONE && (!response.empty() || inFlight) &&
            uint64_t(esp_timer_get_time() / 1000) < shutdownAfter) {
            // Let the accepted settings reply finish, bounded even for a silent peer.
        } else {
            if (!desired) {
                coreDisconnect(session);
                session = {false, false, coreNewSession()};
                response.clear();
                offset = 0;
                retryAt = UINT64_MAX;
                subscribed = false;
                inFlight = false;
                pairingOpen = false;
                pendingCode = -1;
                pendingConnection = BLE_HS_CONN_HANDLE_NONE;
                ++generation;
                responseGeneration = generation;
            }
            if (desired &&
                bleLinkCheckEnabled(true, coreApplicationReserve()) != flint::Error::ok) {
                transitionAttempted = true;
                state = "memory_failed";
                lifecycleError = ESP_ERR_NO_MEM;
                return;
            }
            startTransition(desired);
            return;
        }
    }
    if (!requests || !initialized)
        return;
    if (pairingOpen && !windowOpen()) {
        char ignored[64];
        bleLinkPairingCommand("reject", ignored, sizeof(ignored));
    }
    const auto currentGeneration = generation.load();
    if (responseGeneration != currentGeneration) {
        coreDisconnect(session);
        session = {false, false, coreNewSession()};
        response.clear();
        offset = 0;
        inFlight = false;
        responseGeneration = currentGeneration;
        retryAt = UINT64_MAX;
    }
    if (!response.empty() && !inFlight && offset == response.size()) {
        response.clear();
        offset = 0;
    }
    static Request request;
    if (response.empty()) {
        flint::Frame reply;
        if (coreTakeReply(session, reply)) {
            response = flint::encodeFrame(reply);
            offset = 0;
        }
    }
    if (response.empty() && xQueueReceive(requests, &request, 0) == pdTRUE) {
        if (request.connection == connection && request.generation == generation && subscribed &&
            trusted(request.connection)) {
            session.authenticated = true;
            flint::Frame frame{request.method, request.id, false,
                flint::Bytes(request.bytes, request.bytes + request.size)};
            if (frame.method == flint::Method::hello) {
                coreDisconnect(session);
                session = {true, false, coreNewSession()};
            }
            // Only a local USB session may authorize new BLE bonds.
            if (frame.method == flint::Method::pairing) {
                flint::Writer error;
                error.n(uint16_t(flint::Error::permission_denied), 2);
                response = flint::encodeFrame({frame.method, frame.id, true, error.data});
            } else if (auto reply = coreRequest(frame, session))
                response = flint::encodeFrame(*reply);
            offset = 0;
        }
    }
    if (response.empty() && subscribed && session.authenticated) {
        flint::Frame event;
        if (coreTakeCompanionEvent(session, event)) {
            response = flint::encodeFrame(event);
            offset = 0;
        }
    }
    if (currentGeneration != generation.load()) {
        coreWake(CoreWakeBle);
        return;
    }
    if (response.empty() || inFlight || connection == BLE_HS_CONN_HANDLE_NONE || !subscribed)
        return;
    if (offset == response.size()) {
        response.clear();
        return;
    }
    auto count = std::min<size_t>(20, response.size() - offset);
    auto *packet = ble_hs_mbuf_from_flat(response.data() + offset, count);
    if (!packet) {
        retryAt = uint64_t(esp_timer_get_time() / 1000) + 10;
        return;
    }
    inFlight = true;
    if (ble_gatts_indicate_custom(connection, txHandle, packet) == 0) {
        offset += count;
        txBytes += count;
        retryAt = UINT64_MAX;
    } else {
        ++txErrors;
        inFlight = false;
        retryAt = uint64_t(esp_timer_get_time() / 1000) + 10;
    }
}
uint64_t bleLinkNextWake() {
    if (workerBusy || recovery.blocked())
        return UINT64_MAX;
    if (!transitionAttempted && desired != initialized) {
        if (desired || connection == BLE_HS_CONN_HANDLE_NONE || (response.empty() && !inFlight))
            return 0;
        return std::min(retryAt, shutdownAfter);
    }
    auto next = retryAt;
    if (response.empty() && subscribed && session.authenticated)
        next = coreReplyReady(session) ? 0 : std::min(next, coreCompanionNextWake(session));
    if (pairingOpen) {
        const auto elapsed = uint32_t(nowMs() - pairingStarted.load());
        const auto remaining = elapsed >= 60000 ? 0 : 60000 - elapsed;
        next = std::min(next, uint64_t(esp_timer_get_time() / 1000) + remaining);
    }
    return next;
}
void bleLinkDiagnostics(flint::Values &values) {
    values["ble_policy_enabled"] = desired ? "1" : "0";
    values["ble_transition_active"] = workerBusy ? "1" : "0";
    values["ble_worker_watermark_bytes"] = std::to_string(workerStackWatermark.load());
    values["ble_lifecycle_error"] = std::to_string(lifecycleError.load());
    values["ble_rx_bytes"] = std::to_string(rxBytes.load());
    values["ble_tx_bytes"] = std::to_string(txBytes.load());
    values["ble_tx_errors"] = std::to_string(txErrors.load());
    values["ble_queue_overflows"] = std::to_string(queueOverflows.load());
    values["ble_queue_peak"] = std::to_string(queuePeak.load());
    values["ble_queue_depth"] =
        std::to_string(!workerBusy && requests ? uxQueueMessagesWaiting(requests) : 0);
    if (hostStackWatermark)
        values["ble_stack_watermark_bytes"] = std::to_string(hostStackWatermark.load());
}
#else
flint::Platform::PairingPrompt bleLinkPairingPrompt() {
    return {};
}
uint64_t bleLinkNextWake() {
    return UINT64_MAX;
}
void bleLinkDiagnostics(flint::Values &) {}
flint::BleLinkState bleLinkSnapshot() {
    return flint::BleLinkState::unavailable;
}
const char *bleLinkState() {
    return "disabled";
}
int bleLinkLastDisconnectReason() {
    return 0;
}
int bleLinkLastEncryptionStatus() {
    return -1;
}
void bleLinkBegin() {}
flint::Error bleLinkCheckEnabled(bool, uint32_t) {
    return flint::Error::not_supported;
}
void bleLinkSetEnabled(bool) {}
void bleLinkMaintain() {}
bool bleLinkPairingCommand(const char *, char *, size_t) {
    return false;
}
#endif
