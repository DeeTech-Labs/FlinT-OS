#include "core/bridge.h"
#include "freertos/task.h"
#include "hardware/peripherals.h"
#include "hardware/rtc_cycle.h"
#include "modules/pcf85063/pcf85063.h"
#include "modules/qmi8658/qmi8658.h"
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>

#define CHECK(value)                                                                               \
    do {                                                                                           \
        if (!(value)) {                                                                            \
            std::fprintf(stderr, "line %d: %s\n", __LINE__, #value);                               \
            std::abort();                                                                          \
        }                                                                                          \
    } while (false)
namespace {
struct FakeDevice {
    unsigned address{};
    bool used{};
};
std::array<FakeDevice, 4> clients;
std::array<std::array<uint8_t, 256>, 128> registers;
unsigned buses{}, removed{}, timeouts{}, writes{}, serviced{};
uint64_t fakeUs{};
void serviceTouchMock() {
    ++serviced;
}
uint64_t clockMock() {
    return fakeUs;
}
int failRegister = -1;
int failNextReadRegister = -1;
} // namespace
esp_err_t i2c_new_master_bus(const i2c_master_bus_config_t *config, i2c_master_bus_handle_t *bus) {
    CHECK(config->sda_io_num == 11 && config->scl_io_num == 10);
    ++buses;
    *bus = reinterpret_cast<void *>(1);
    return ESP_OK;
}
esp_err_t i2c_del_master_bus(i2c_master_bus_handle_t) {
    std::abort();
}
esp_err_t i2c_master_bus_add_device(i2c_master_bus_handle_t bus, const i2c_device_config_t *config,
    i2c_master_dev_handle_t *device) {
    CHECK(bus && config->scl_speed_hz == 400000);
    for (auto &client : clients)
        if (!client.used) {
            client = {unsigned(config->device_address), true};
            *device = &client;
            return ESP_OK;
        }
    std::abort();
}
esp_err_t i2c_master_bus_rm_device(i2c_master_dev_handle_t device) {
    auto &client = *static_cast<FakeDevice *>(device);
    CHECK(client.used);
    client.used = false;
    ++removed;
    return ESP_OK;
}
esp_err_t i2c_master_transmit(
    i2c_master_dev_handle_t device, const uint8_t *data, size_t size, int timeout) {
    CHECK(timeout == 5 && size >= 2 && size <= 17);
    fakeUs += 25;
    ++writes;
    if (data[0] == failRegister) {
        ++timeouts;
        return ESP_ERR_TIMEOUT;
    }
    auto &memory = registers[static_cast<FakeDevice *>(device)->address];
    std::copy_n(data + 1, size - 1, memory.data() + data[0]);
    return ESP_OK;
}
esp_err_t i2c_master_transmit_receive(i2c_master_dev_handle_t device, const uint8_t *reg, size_t tx,
    uint8_t *data, size_t size, int timeout) {
    fakeUs += 25;
    CHECK(tx == 1 && timeout == 5);
    if (*reg == failRegister || *reg == failNextReadRegister) {
        if (*reg == failNextReadRegister)
            failNextReadRegister = -1;
        ++timeouts;
        return ESP_ERR_TIMEOUT;
    }
    auto &memory = registers[static_cast<FakeDevice *>(device)->address];
    std::copy_n(memory.data() + *reg, size, data);
    return ESP_OK;
}
namespace {
void (*workerEntry)(void *);
unsigned cycles;
struct StopWorker {};
} // namespace

BaseType_t xTaskCreate(
    void (*entry)(void *), const char *, unsigned, void *, unsigned, TaskHandle_t *handle) {
    workerEntry = entry;
    *handle = &cycles;
    return pdPASS;
}
void vTaskDelay(TickType_t) {}
unsigned uxTaskGetStackHighWaterMark(TaskHandle_t) {
    return 0;
}
BaseType_t xTaskNotify(TaskHandle_t handle, uint32_t, int) {
    CHECK(handle == &cycles);
    return pdPASS;
}
BaseType_t xTaskNotifyFromISR(TaskHandle_t handle, uint32_t bits, int action, BaseType_t *woken) {
    *woken = pdFALSE;
    return xTaskNotify(handle, bits, action);
}
void coreWake(uint32_t reason) {
    CHECK(reason == CoreWakeWork);
}
BaseType_t xTaskNotifyWait(uint32_t, uint32_t, uint32_t *reason, TickType_t) {
    using flint::Error;
    static uint64_t ticket{};
    bool complete{};
    uint64_t epoch{};
    switch (++cycles) {
    case 1:
        CHECK(deviceRtcRequest(1700000000, ticket) == Error::ok && ticket != 0);
        CHECK(deviceRtcResult(ticket, complete) == Error::ok && !complete);
        CHECK(deviceRtcRequest(4102444799, ticket) == Error::invalid_state);
        break;
    case 2: {
        CHECK(deviceRtcResult(ticket, complete) == Error::ok && complete);
        CHECK(deviceRtcReadEpoch(epoch) == Error::ok && epoch >= 1700000000);
        const auto old = ticket;
        CHECK(deviceRtcRequest(4102444799, ticket) == Error::ok && ticket != old);
        CHECK(deviceRtcResult(old, complete) == Error::stale_handle && !complete);
        break;
    }
    case 3:
        CHECK(deviceRtcResult(ticket, complete) == Error::ok && complete);
        CHECK(deviceRtcReadEpoch(epoch) == Error::ok && epoch >= 4102444799);
        failNextReadRegister = 0;
        CHECK(deviceRtcRequest(1700000001, ticket) == Error::ok);
        break;
    case 4:
        CHECK(deviceRtcResult(ticket, complete) == Error::io_error && complete);
        CHECK(deviceRtcReadEpoch(epoch) == Error::source_unavailable);
        throw StopWorker{};
    default:
        std::abort();
    }
    *reason = 1;
    return pdTRUE;
}

int main() {
    using namespace flint::modules;
    deviceI2cWorkerHooks(serviceTouchMock, clockMock);
    auto bus = deviceI2cBus();
    CHECK(bus == deviceI2cBus() && buses == 1);
    auto &clock = registers[0x51];
    const std::array<uint8_t, 7> date{0x59, 0x58, 0x23, 0x29, 0x04, 0x02, 0x24};
    std::copy(date.begin(), date.end(), clock.begin() + 4);
    {
        Pcf85063 rtc;
        CHECK(rtc.begin(bus) == ESP_OK);
        std::tm time{};
        CHECK(rtc.read(time) == ESP_OK);
        CHECK(time.tm_year == 124 && time.tm_mon == 1 && time.tm_mday == 29 && time.tm_hour == 23);
        clock[4] |= 0x80;
        CHECK(rtc.read(time) == ESP_ERR_INVALID_RESPONSE);
        clock[4] &= 0x7f;
        clock[5] = 0x6a;
        CHECK(rtc.read(time) == ESP_ERR_INVALID_RESPONSE);
        clock[5] = 0;
        clock[10] = 0x23;
        CHECK(rtc.read(time) == ESP_ERR_INVALID_RESPONSE);
        clock[10] = 0x24;
        CHECK(rtc.read(time) == ESP_OK);
        time.tm_year = 123;
        const auto before = writes;
        CHECK(rtc.set(time) == ESP_ERR_INVALID_ARG && before == writes);
        time.tm_year = 124;
        time.tm_sec = 5;
        CHECK(rtc.set(time) == ESP_OK && clock[4] == 5 && !(clock[0] & 0x20));
        failRegister = 4;
        CHECK(rtc.set(time) == ESP_ERR_TIMEOUT);
        failRegister = -1;
        CHECK(clock[0] & 0x20);
        CHECK(rtc.read(time) == ESP_ERR_INVALID_STATE);
        time = {};
        time.tm_year = 125;
        time.tm_mon = 0;
        time.tm_mday = 1;
        CHECK(rtc.set(time) == ESP_OK);
        CHECK(rtc.read(time) == ESP_OK);
    }
    CHECK(removed == 1);
    {
        Qmi8658 wrong;
        CHECK(wrong.begin(bus) == ESP_ERR_NOT_SUPPORTED && !wrong.ready());
    }
    CHECK(removed == 2);
    auto &motion = registers[0x6b];
    motion[0] = 5;
    {
        Qmi8658 imu;
        MotionSample sample;
        CHECK(imu.begin(bus) == ESP_OK);
        CHECK(motion[2] == 0x41 && motion[8] == 0);
        CHECK(imu.read(sample) == ESP_ERR_INVALID_STATE);
        CHECK(imu.enable(true) == ESP_OK && motion[8] == 0x83);
        CHECK(motion[3] == 8 && motion[4] == 0x58);
        CHECK(imu.enable(true, 20) == ESP_OK && motion[3] == 7 && motion[4] == 0x57);
        CHECK(imu.enable(true, 1000) == ESP_OK && motion[3] == 8 && motion[4] == 0x58);
        CHECK(imu.read(sample) == ESP_ERR_NOT_FOUND);
        motion[0x2e] = 3;
        const uint8_t bytes[]{0, 0x40, 0, 0xc0, 0xff, 0xff, 1, 0, 0, 0x80, 0xff, 0x7f};
        std::copy_n(bytes, sizeof(bytes), motion.begin() + 0x35);
        CHECK(imu.read(sample) == ESP_OK);
        CHECK((sample.acceleration == std::array<int16_t, 3>{16384, -16384, -1}));
        CHECK((sample.angularVelocity == std::array<int16_t, 3>{1, -32768, 32767}));
        failRegister = 0x35;
        CHECK(imu.read(sample) == ESP_ERR_TIMEOUT);
        failRegister = -1;
        CHECK((sample.acceleration == std::array<int16_t, 3>{}));
        CHECK(imu.enable(false) == ESP_OK && motion[2] == 0x41 && motion[8] == 0);
    }
    CHECK(removed == 3 && timeouts == 2 && buses == 1);
    const auto metrics = deviceI2cMetrics();
    CHECK(metrics.transfers == serviced && metrics.errors == timeouts);
    CHECK(metrics.maxTransferUs == 25 && metrics.totalTransferUs == 25 * metrics.transfers);
    for (const auto &client : clients)
        CHECK(!client.used);
    {
        using namespace flint::hardware;
        Pcf85063 rtc;
        CHECK(rtc.begin(bus) == ESP_OK);
        std::tm requested{};
        CHECK(rtcFromEpoch(1709251199, requested));
        const auto baseline = deviceI2cMetrics().transfers;
        RtcSchedule schedule{500};
        uint64_t at = 100;
        const auto poll = [&](const std::tm *sync = nullptr) {
            return serviceRtc(
                rtc, at, schedule, sync, [&] { return at; }, [&] { return rtc.begin(bus); });
        };
        const auto cycle = poll(&requested);
        const auto transactions = deviceI2cMetrics().transfers - baseline;
        std::printf("RTC I2C transactions on verified write: %u\n", unsigned(transactions));
        CHECK(transactions == 6);
        CHECK(cycle.read && cycle.readStatus == ESP_OK && cycle.writeStatus == ESP_OK);
        CHECK(cycle.epoch == 1709251199 && cycle.sampledAt == at);
        CHECK(schedule.next == cycle.sampledAt + 30000);
        const auto afterWrite = deviceI2cMetrics().transfers;
        at = schedule.next - 1;
        CHECK(!poll().read && deviceI2cMetrics().transfers == afterWrite);
        at = schedule.next;
        const auto periodic = poll();
        CHECK(periodic.read && periodic.readStatus == ESP_OK &&
            deviceI2cMetrics().transfers == afterWrite + 2);

        failRegister = 4;
        const auto failed = poll(&requested);
        CHECK(failed.read && failed.writeStatus == ESP_ERR_TIMEOUT &&
            failed.readStatus == ESP_ERR_INVALID_STATE && schedule.next == at + 100);
        failRegister = -1;
        const auto recovery = poll(&requested);
        CHECK(recovery.read && recovery.writeStatus == ESP_OK && recovery.readStatus == ESP_OK);
        failNextReadRegister = 4;
        const auto unverified = poll(&requested);
        CHECK(unverified.read && unverified.writeStatus == ESP_ERR_TIMEOUT &&
            unverified.readStatus == ESP_OK && unverified.epoch == 1709251199);
    }
    {
        using namespace flint::hardware;
        Pcf85063 rtc;
        std::copy(date.begin(), date.end(), clock.begin() + 4);
        RtcSchedule schedule;
        RtcCache cache;
        uint64_t at = 0, epoch{};
        const auto poll = [&](const std::tm *sync = nullptr) {
            return serviceRtc(
                rtc, at, schedule, sync, [&] { return at; }, [&] { return rtc.begin(bus); });
        };
        const auto reject = [&](esp_err_t error, unsigned delay) {
            const auto cycle = poll();
            CHECK(cycle.read && cycle.readStatus == error && !cycle.epoch);
            CHECK(!cache.publish(cycle, false) && !cache.read(at, epoch));
            CHECK(schedule.next == at + delay);
            const auto transfers = deviceI2cMetrics().transfers;
            at = schedule.next - 1;
            CHECK(!poll().read && deviceI2cMetrics().transfers == transfers);
            ++at;
        };

        // Startup can finish after Core has already checked an empty mailbox.
        CHECK(!cache.read(at, epoch));
        failNextReadRegister = 0;
        reject(ESP_ERR_TIMEOUT, 100);
        CHECK(!rtc.ready());
        clock[4] |= 0x80;
        reject(ESP_ERR_INVALID_RESPONSE, 500);
        CHECK(rtc.ready());
        clock[4] &= 0x7f;
        clock[5] = 0x6a;
        reject(ESP_ERR_INVALID_RESPONSE, 2000);
        clock[5] = 0x59;
        clock[10] = 0x00; // Valid 2000-02-29, outside the trusted boot range.
        reject(ESP_ERR_INVALID_RESPONSE, 30000);
        reject(ESP_ERR_INVALID_RESPONSE, 30000);
        clock[10] = 0x24;
        const auto first = poll();
        CHECK(!cache.read(at, epoch));
        CHECK(cache.publish(first, false) && schedule.next == at + 30000);
        CHECK(cache.read(at + 1200, epoch) && epoch == 1709251200);
        CHECK(!cache.read(at - 1, epoch));
        at = schedule.next;
        CHECK(!cache.publish(poll(), false)); // Healthy periodic reads never wake Core.
        at = schedule.next;
        failNextReadRegister = 4;
        reject(ESP_ERR_TIMEOUT, 100);
        CHECK(cache.publish(poll(), false) && cache.read(at, epoch));

        // A time_set arriving mid-read supersedes the old result, even before its deadline.
        at = schedule.next;
        const auto previous = poll();
        CHECK(cache.beginWrite() && !cache.beginWrite());
        CHECK(!cache.publish(previous, false) && !cache.read(at, epoch));
        std::tm requested{};
        CHECK(rtcFromEpoch(1800000000, requested));
        const auto sync = poll(&requested);
        CHECK(cache.publish(sync, true) && cache.read(at, epoch) && epoch == 1800000000);
        CHECK(schedule.next == at + 30000);
        CHECK(cache.beginWrite() && !cache.read(at, epoch));
        failNextReadRegister = 0; // Failed write followed by an independent old-clock read.
        CHECK(rtcFromEpoch(1800000100, requested));
        const auto failed = poll(&requested);
        CHECK(failed.writeStatus == ESP_ERR_TIMEOUT && failed.epoch == 1800000000);
        CHECK(cache.publish(failed, true) && !cache.read(at, epoch));
        at = schedule.next;
        CHECK(!cache.publish(poll(), false) && !cache.read(at, epoch));
        CHECK(cache.beginWrite() && cache.publish(poll(&requested), true));
        CHECK(cache.read(at, epoch) && epoch == 1800000100);
    }
    // Run the actual worker against the same emulated PCF85063. Advance a request
    // at each task wait, after the preceding result has been published.
    using flint::Error;
    uint64_t token{};
    bool complete = true;
    CHECK(deviceRtcResult(0, complete) == Error::stale_handle && !complete);
    CHECK(deviceRtcRequest(1699999999, token) == Error::invalid_argument);
    CHECK(deviceRtcRequest(4102444800, token) == Error::invalid_argument);
    CHECK(deviceRtcRequest(1700000000, token) == Error::source_unavailable);
    deviceHardwareBegin();
    CHECK(workerEntry);
    try {
        workerEntry(nullptr);
    } catch (const StopWorker &) {
        CHECK(cycles == 4);
    }
    std::puts("RTC integrity, failed writes, IMU locking/raw data, shared I2C and RAII: passed");
}
