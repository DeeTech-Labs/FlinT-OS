#include "core/bridge.h"
#include "core/wait.h"
#include "driver/usb_serial_jtag_select.h"
#include "esp_freertos_hooks.h"
#include "freertos/task.h"
#include "usb/usb_link.h"
#include <cinttypes>
#include <cstdio>
#include <deque>
#include <stdexcept>

#define CHECK(x)                                                                                   \
    do {                                                                                           \
        if (!(x))                                                                                  \
            throw std::runtime_error(#x);                                                          \
    } while (false)
int64_t usbTestClock = 0;
namespace {
bool connected = true, backpressure = false;
unsigned requests{}, disconnects{}, installs{}, uninstalls{}, wakes{};
unsigned failedInstalls{};
TickType_t waited{};
bool zeroBitNotification{};
esp_err_t installFailure = ESP_ERR_NO_MEM;
uint64_t sessionId{}, lastSession{};
size_t rxCapacity{};
std::deque<uint8_t> incoming;
flint::Bytes outgoing;
void (*tickHook)(){};
usj_select_notif_callback_t callback{};
bool eventPending{};
bool asyncRequested{};
uint64_t asyncSession{};
std::optional<flint::Frame> deferred;
unsigned drainOwner() {
    unsigned passes = 0;
    while (wakes || usbLinkNextWake() != UINT64_MAX) {
        CHECK(++passes <= 32);
        wakes = 0;
        usbLinkMaintain();
    }
    return passes;
}
void feed(const flint::Frame &frame) {
    const auto bytes = flint::encodeFrame(frame);
    CHECK(incoming.size() + bytes.size() <= rxCapacity);
    incoming.insert(incoming.end(), bytes.begin(), bytes.end());
    int ignored = 0;
    if (callback)
        callback(USJ_SELECT_READ_NOTIF, &ignored);
}
void unplug() {
    connected = false;
    tickHook();
    usbTestClock += 20000;
    tickHook();
    usbLinkMaintain();
}
void replug() {
    connected = true;
    tickHook();
    usbLinkMaintain();
}
} // namespace
BaseType_t xTaskNotifyWait(
    uint32_t clearEntry, uint32_t clearExit, uint32_t *bits, TickType_t ticks) {
    CHECK(clearEntry == 0 && clearExit == UINT32_MAX);
    waited = ticks;
    *bits = wakes;
    wakes = 0;
    return *bits || zeroBitNotification ? pdTRUE : pdFALSE;
}
TaskHandle_t xTaskGetCurrentTaskHandle() {
    return reinterpret_cast<void *>(1);
}
BaseType_t xTaskNotifyFromISR(TaskHandle_t, uint32_t bits, int, BaseType_t *) {
    wakes |= bits;
    return pdTRUE;
}
esp_err_t esp_register_freertos_tick_hook_for_cpu(void (*hook)(), unsigned cpu) {
    CHECK(cpu == 0);
    tickHook = hook;
    return ESP_OK;
}
bool usb_serial_jtag_is_connected() {
    return connected;
}
esp_err_t usb_serial_jtag_driver_install(usb_serial_jtag_driver_config_t *config) {
    CHECK(config->rx_buffer_size >= flint::MaxPayload + 40 &&
        config->rx_buffer_size < flint::MaxPayload + 104);
    CHECK(config->tx_buffer_size == 2048);
    rxCapacity = config->rx_buffer_size;
    ++installs;
    if (failedInstalls) {
        --failedInstalls;
        return installFailure;
    }
    return ESP_OK;
}
esp_err_t usb_serial_jtag_driver_uninstall() {
    ++uninstalls;
    incoming.clear();
    return ESP_OK;
}
void usb_serial_jtag_set_select_notif_callback(usj_select_notif_callback_t value) {
    callback = value;
}
bool usb_serial_jtag_read_ready() {
    return !incoming.empty();
}
int usb_serial_jtag_read_bytes(void *buffer, uint32_t size, uint32_t wait) {
    CHECK(wait == 0 && size <= 256);
    auto *bytes = static_cast<uint8_t *>(buffer);
    unsigned count = 0;
    while (count < size && !incoming.empty()) {
        bytes[count++] = incoming.front();
        incoming.pop_front();
    }
    return int(count);
}
int usb_serial_jtag_write_bytes(const void *buffer, size_t size, uint32_t wait) {
    CHECK(wait == 0 && size <= 256);
    if (backpressure)
        return 0;
    const auto *bytes = static_cast<const uint8_t *>(buffer);
    outgoing.insert(outgoing.end(), bytes, bytes + size);
    return int(size);
}
void coreWake(uint32_t reason) {
    wakes |= reason;
}
uint64_t coreNewSession() {
    return ++sessionId;
}
void coreDisconnect(flint::Session &session) {
    ++disconnects;
    if (session.id == asyncSession)
        deferred.reset();
}
std::optional<flint::Frame> coreRequest(const flint::Frame &frame, flint::Session &session) {
    ++requests;
    lastSession = session.id;
    session.compatible = true;
    if (frame.method == flint::Method::install_commit) {
        asyncRequested = true;
        asyncSession = session.id;
        return std::nullopt;
    }
    const size_t replySize = frame.method == flint::Method::package_read ? flint::MaxPayload : 800;
    return flint::Frame{frame.method, frame.id, true, flint::Bytes(replySize, uint8_t(frame.id))};
}
bool coreTakeReply(const flint::Session &session, flint::Frame &reply) {
    if (!deferred || session.id != asyncSession)
        return false;
    reply = std::move(*deferred);
    deferred.reset();
    return true;
}
bool coreReplyReady(const flint::Session &session) {
    return deferred && session.id == asyncSession;
}
bool coreTakeCompanionEvent(const flint::Session &, flint::Frame &frame) {
    if (!eventPending)
        return false;
    frame = {flint::Method::companion_state, 0, false, {1, 2}};
    eventPending = false;
    return true;
}
uint64_t coreCompanionNextWake(const flint::Session &) {
    return eventPending ? 0 : UINT64_MAX;
}
int main() {
    try {
        CHECK(usbLinkBegin());
        wakes = 0;
        for (int i = 0; i < 100; ++i)
            tickHook();
        CHECK(wakes == 0); // Inactive link does not wake its owner.
        using flint::firmware::waitForCoreNotification;
        uint64_t timeouts{};
        const auto timed = waitForCoreNotification(100, 111, timeouts);
        CHECK(timed.reason == 0 && timed.waitTicks == 2 && waited == 2 && timeouts == 1);
        const auto due = waitForCoreNotification(100, 100, timeouts);
        CHECK(due.reason == 0 && due.waitTicks == 0 && waited == 0 && timeouts == 2);
        const auto distant = waitForCoreNotification(0, UINT64_MAX - 1, timeouts);
        CHECK(distant.reason == 0 && distant.waitTicks == portMAX_DELAY - 1 &&
            waited == distant.waitTicks && timeouts == 3);
        zeroBitNotification = true;
        const auto signalled = waitForCoreNotification(100, UINT64_MAX, timeouts);
        CHECK(signalled.reason == 0 && signalled.waitTicks == portMAX_DELAY &&
            waited == signalled.waitTicks && timeouts == 3);
        zeroBitNotification = false;
        backpressure = true;
        feed({flint::Method::info, 1, false, {}});
        const auto [reason, waitTicks] = waitForCoreNotification(100, 99, timeouts);
        CHECK(reason == CoreWakeUsbRx && waitTicks == 0 && waited == 0 && timeouts == 3);
        feed({flint::Method::info, 2, false, {}});
        usbLinkMaintain();
        CHECK(requests == 1 && outgoing.empty());
        eventPending = true;
        usbLinkMaintain();
        CHECK(requests == 1 && eventPending); // Backpressure preserves the next request/event.
        backpressure = false;
        int ignored = 0;
        callback(USJ_SELECT_WRITE_NOTIF, &ignored);
        for (int i = 0; i < 15; ++i)
            usbLinkMaintain();
        CHECK(requests == 2 && !eventPending);
        std::vector<flint::Frame> frames;
        flint::FrameParser parser;
        parser.feed(outgoing, [&](flint::Frame frame) { frames.push_back(std::move(frame)); });
        CHECK(frames.size() == 3 && frames[0].id == 1 && frames[1].id == 2);
        CHECK(flint::isCompanionEvent(frames[2]));
        // Disconnect during a partial response discards both adapter/driver buffers.
        outgoing.clear();
        // Grow both adapter buffers with maximum-size frames before closing the session.
        feed({flint::Method::package_read, 3, false, flint::Bytes(flint::MaxPayload, 3)});
        for (unsigned i = 0; i < 20 && outgoing.empty(); ++i)
            usbLinkMaintain();
        CHECK(outgoing.size() == 256);
        flint::Values activeMemory;
        usbLinkDiagnostics(activeMemory);
        const auto rxMemory = std::stoul(activeMemory.at("usb_parser_capacity_bytes"));
        const auto txMemory = std::stoul(activeMemory.at("usb_tx_frame_capacity_bytes"));
        CHECK(rxMemory >= flint::MaxPayload && txMemory >= flint::MaxPayload);
        const auto previousSession = lastSession;
        // Delayed tick callbacks during Flash activity must not look like unplug.
        connected = false;
        for (unsigned i = 0; i < 100; ++i)
            tickHook(); // No elapsed microseconds.
        usbLinkMaintain();
        CHECK(disconnects == 0);
        connected = true;
        tickHook();
        CHECK(disconnects == 0);
        flint::Values glitch;
        usbLinkDiagnostics(glitch);
        CHECK(glitch.at("usb_sof_glitches") == "1" && glitch.at("usb_disconnects") == "0");
        connected = false;
        tickHook();
        usbTestClock += 19999;
        tickHook();
        connected = true;
        tickHook();
        usbLinkMaintain();
        usbLinkDiagnostics(glitch);
        CHECK(glitch.at("usb_sof_glitches") == "2" && glitch.at("usb_disconnects") == "0");
        CHECK(disconnects == 0 && uninstalls == 0);
        connected = false;
        tickHook();
        usbTestClock += 19999;
        tickHook();
        usbLinkMaintain();
        CHECK(disconnects == 0);
        ++usbTestClock;
        tickHook();
        usbLinkMaintain();
        CHECK(disconnects == 1 && uninstalls == 1);
        flint::Values disconnectedMemory;
        usbLinkDiagnostics(disconnectedMemory);
        CHECK(disconnectedMemory.at("usb_disconnects") == "1");
        CHECK(disconnectedMemory.at("usb_sof_glitches") == "2");
        const auto disconnectedRx = std::stoul(disconnectedMemory.at("usb_parser_capacity_bytes"));
        const auto disconnectedTx = std::stoul(disconnectedMemory.at("usb_tx_frame_capacity_bytes"));
        std::printf("USB adapter capacity after full-size frame (RX/TX): %lu/%lu -> %lu/%lu\n",
            rxMemory, txMemory, disconnectedRx, disconnectedTx);
        CHECK(disconnectedRx == 0 && disconnectedTx == 0);
        outgoing.clear();
        connected = true;
        tickHook();
        usbLinkMaintain();
        CHECK(installs == 2);
        feed({flint::Method::info, 4, false, {}});
        for (int i = 0; i < 6; ++i)
            usbLinkMaintain();
        CHECK(lastSession != previousSession);
        frames.clear();
        parser.reset();
        parser.feed(outgoing, [&](flint::Frame frame) { frames.push_back(std::move(frame)); });
        CHECK(frames.size() == 1 && frames[0].id == 4);
        outgoing.clear();
        feed({flint::Method::install_commit, 9, false, {}});
        usbLinkMaintain();
        CHECK(asyncRequested && outgoing.empty());
        deferred = flint::Frame{flint::Method::install_commit, 9, true, flint::Bytes(800, 9)};
        CHECK(usbLinkNextWake() == 0);
        for (int i = 0; i < 6; ++i)
            usbLinkMaintain();
        frames.clear();
        parser.reset();
        parser.feed(outgoing, [&](flint::Frame frame) { frames.push_back(std::move(frame)); });
        CHECK(frames.size() == 1 && frames[0].id == 9 && frames[0].reply);
        // The owner cannot drain while painting. A maximum normal frame and
        // empty deferred commit must fit the driver together without dropping bytes.
        outgoing.clear();
        const auto previousRequests = requests;
        feed({flint::Method::install_commit, 10, false, {}});
        feed({flint::Method::info, 11, false, flint::Bytes(flint::MaxPayload, 7)});
        for (unsigned i = 0; i < 30; ++i)
            usbLinkMaintain();
        CHECK(requests == previousRequests + 2 && incoming.empty());
        frames.clear();
        parser.reset();
        parser.feed(outgoing, [&](flint::Frame frame) { frames.push_back(std::move(frame)); });
        CHECK(frames.size() == 1 && frames[0].id == 11);
        // Fake driver accepts all writes without a later TX interrupt. The only pending
        // work should be unfinished frame chunks and unread buffered requests.
        outgoing.clear();
        wakes = 0;
        feed({flint::Method::info, 12, false, {}});
        const auto replyPasses = drainOwner();
        CHECK(outgoing.size() == 820);
        eventPending = true;
        const auto eventPasses = drainOwner();
        CHECK(!eventPending && outgoing.size() == 842);
        std::printf("USB owner passes: 820-byte reply %u, 22-byte event %u\n",
            replyPasses, eventPasses);
        CHECK(replyPasses == 4 && eventPasses == 1);
        outgoing.clear();
        feed({flint::Method::info, 13, false, {}});
        feed({flint::Method::info, 14, false, {}});
        CHECK(drainOwner() == 8 && outgoing.size() == 1640);
        frames.clear();
        parser.reset();
        parser.feed(outgoing, [&](flint::Frame frame) { frames.push_back(std::move(frame)); });
        CHECK(frames.size() == 2 && frames[0].id == 13 && frames[1].id == 14);

        // The owner can miss both edges while busy. Count each confirmed disconnect
        // even if both reconnects happen before the next maintenance pass.
        const auto before = disconnects;
        flint::Values rapid;
        for (unsigned i = 0; i < 2; ++i) {
            connected = false;
            tickHook();
            usbTestClock += 20000;
            tickHook();
            tickHook(); // Still absent, no new transition.
            connected = true;
            tickHook();
            usbLinkDiagnostics(rapid);
            CHECK(rapid.at("usb_disconnects") == std::to_string(i + 2));
        }
        usbLinkMaintain();
        CHECK(disconnects == before + 1);
        usbLinkDiagnostics(rapid);
        CHECK(rapid.at("usb_disconnects") == "3");
        CHECK(rapid.at("usb_sof_glitches") == "2");

        // If a transient shortage prevents driver allocation, a cable cycle is not required.
        unplug();
        failedInstalls = 1;
        const auto beforeReconnect = installs;
        replug();
        CHECK(!callback && installs == beforeReconnect + 1);
        const auto retry = usbLinkNextWake();
        std::printf("USB reconnect after NO_MEM: next wake %" PRIu64 "\n", retry);
        CHECK(retry == uint64_t(usbTestClock / 1000) + 100);
        usbTestClock = int64_t(retry * 1000 - 1);
        usbLinkMaintain();
        CHECK(!callback && installs == beforeReconnect + 1);
        ++usbTestClock;
        usbLinkMaintain();
        CHECK(callback && installs == beforeReconnect + 2 && usbLinkNextWake() == UINT64_MAX);
        outgoing.clear();
        feed({flint::Method::info, 15, false, {}});
        for (unsigned i = 0; i < 4; ++i)
            usbLinkMaintain();
        frames.clear();
        parser.reset();
        parser.feed(outgoing, [&](flint::Frame frame) { frames.push_back(std::move(frame)); });
        CHECK(frames.size() == 1 && frames[0].id == 15);

        // Exhaust the reconnect budget, then ensure a new physical session resets it.
        unplug();
        failedInstalls = 3;
        const auto beforeExhaustion = installs;
        replug();
        for (unsigned i = 0; i < 2; ++i) {
            const auto next = usbLinkNextWake();
            CHECK(next != UINT64_MAX);
            usbTestClock = int64_t(next * 1000);
            usbLinkMaintain();
        }
        CHECK(!callback && installs == beforeExhaustion + 3 && usbLinkNextWake() == UINT64_MAX);
        usbTestClock += 1000000;
        usbLinkMaintain();
        CHECK(!callback && installs == beforeExhaustion + 3);
        unplug();
        replug();
        CHECK(callback && installs == beforeExhaustion + 4);

        // Unplugging before the next retry cancels the timer.
        unplug();
        failedInstalls = 1;
        replug();
        CHECK(usbLinkNextWake() != UINT64_MAX);
        unplug();
        const auto beforeCancelledRetry = installs;
        usbTestClock += 1000000;
        usbLinkMaintain();
        CHECK(!callback && installs == beforeCancelledRetry && usbLinkNextWake() == UINT64_MAX);

        // A permanent configuration error does not schedule repeated work.
        installFailure = ESP_ERR_INVALID_ARG;
        failedInstalls = 1;
        replug();
        CHECK(!callback && usbLinkNextWake() == UINT64_MAX);
        flint::Values status;
        usbLinkDiagnostics(status);
        CHECK(status.at("usb_init_error") == std::to_string(ESP_ERR_INVALID_ARG));
        puts("USB bounded RX/TX, whole frames, backpressure, wakeups and disconnect: passed");
        return 0;
    } catch (const std::exception &error) {
        fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
