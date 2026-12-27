#include "modules/cst816/cst816.h"
#include "core/bridge.h"
#include "driver/gpio.h"
#include "hardware/i2c.h"
#include "hardware/peripherals.h"
#include "input/touch.h"
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#define CHECK(value)                                                                               \
    do {                                                                                           \
        if (!(value)) {                                                                            \
            std::fprintf(stderr, "line %d: %s\n", __LINE__, #value);                               \
            std::abort();                                                                          \
        }                                                                                          \
    } while (false)

namespace {
int operation{}, failAt{}, buses{}, devices{}, handlers{}, wakes{};
uint8_t chip = 0xb5;
std::array<uint8_t, 5> contact{};
unsigned reports{}, notifications{};
bool irqPending{}, irqDuringRead{};
uint64_t generation{};
std::vector<flint::InputEvent> events;
void (*irq)(void *){};
void *irqContext{};
esp_err_t result() {
    return ++operation == failAt ? ESP_ERR_TIMEOUT : ESP_OK;
}
void wake(void *value) {
    CHECK(value == &wakes);
    ++wakes;
}
} // namespace
esp_err_t i2c_new_master_bus(const i2c_master_bus_config_t *, i2c_master_bus_handle_t *out) {
    auto e = result();
    if (!e) {
        *out = &buses;
        ++buses;
    }
    return e;
}
esp_err_t i2c_del_master_bus(i2c_master_bus_handle_t) {
    --buses;
    return ESP_OK;
}
esp_err_t i2c_master_bus_add_device(
    i2c_master_bus_handle_t, const i2c_device_config_t *config, i2c_master_dev_handle_t *out) {
    CHECK(config->device_address == 0x15);
    auto e = result();
    if (!e) {
        *out = &devices;
        ++devices;
    }
    return e;
}
esp_err_t i2c_master_bus_rm_device(i2c_master_dev_handle_t) {
    --devices;
    return ESP_OK;
}
esp_err_t i2c_master_transmit(
    i2c_master_dev_handle_t, const uint8_t *data, size_t size, int timeout) {
    CHECK(size == 2 && data[0] == 0xfa && data[1] == 0x20 && timeout == 5);
    return result();
}
esp_err_t i2c_master_transmit_receive(i2c_master_dev_handle_t, const uint8_t *data, size_t size,
    uint8_t *out, size_t count, int timeout) {
    CHECK(size == 1 && timeout == 5);
    auto e = result();
    if (e)
        return e;
    if (data[0] == 0xa7) {
        CHECK(count == 1);
        *out = chip;
    } else {
        CHECK(data[0] == 2 && count == 5);
        std::memcpy(out, contact.data(), count);
        ++reports;
        if (irqDuringRead) {
            irqDuringRead = false;
            irq(irqContext);
        }
    }
    return ESP_OK;
}
esp_err_t gpio_config(const gpio_config_t *config) {
    if (config->pin_bit_mask == (1ULL << 14))
        CHECK(config->mode == GPIO_MODE_INPUT && config->pull_up_en == GPIO_PULLUP_ENABLE);
    return result();
}
esp_err_t gpio_set_level(gpio_num_t, int) {
    return result();
}
esp_err_t gpio_intr_disable(gpio_num_t) {
    return ESP_OK;
}
esp_err_t gpio_intr_enable(gpio_num_t) {
    return result();
}
esp_err_t gpio_set_intr_type(gpio_num_t pin, int trigger) {
    CHECK(pin == 14 && trigger == GPIO_INTR_NEGEDGE);
    return result();
}
esp_err_t gpio_install_isr_service(int) {
    return result();
}
esp_err_t gpio_isr_handler_add(gpio_num_t, void (*fn)(void *), void *arg) {
    auto e = result();
    if (!e) {
        irq = fn;
        irqContext = arg;
        ++handlers;
    }
    return e;
}
esp_err_t gpio_isr_handler_remove(gpio_num_t) {
    --handlers;
    irq = nullptr;
    return ESP_OK;
}

i2c_master_bus_handle_t deviceI2cBus() {
    return &buses;
}
void deviceHardwareWakeFromIsr() {
    ++notifications;
    irqPending = true;
}
void coreWake(uint32_t) {}
uint64_t coreRuntimeGeneration() {
    return generation;
}
flint::Error corePostInput(flint::InputEvent event) {
    events.push_back(event);
    return flint::Error::ok;
}

// Match serviceTouch(): an IRQ during the I2C transfer is handled on the next worker pass.
static void serviceTouch(uint64_t at) {
    if (irqPending) {
        irqPending = false;
        touchWorkerInterrupt();
    }
    touchWorkerMaintain(at);
}

static void checkIrqRate(uint64_t at) {
    using flint::InputKind;
    events.clear();
    const auto before = reports, wakesBefore = notifications;
    contact = {1, 0, 119, 1, 12};
    irq(irqContext);
    serviceTouch(at);
    CHECK(reports == before + 1 && touchWorkerNextWake() == at + 16);

    contact = {1, 0x80, 119, 0, 90};
    for (unsigned i = 0; i < 64; ++i) {
        irq(irqContext);
        serviceTouch(at + i / 4);
    }
    CHECK(reports == before + 1 && touchWorkerNextWake() == at + 16);
    CHECK(notifications <= wakesBefore + 2);
    serviceTouch(at + 16);
    CHECK(reports == before + 2);

    // A new contact can arrive as the previous release is being read. Defer that IRQ
    // without losing it or immediately triggering another I2C read.
    contact = {};
    irqDuringRead = true;
    serviceTouch(at + 32);
    CHECK(irqPending && reports == before + 3);
    contact = {1, 0, 120, 0, 65};
    serviceTouch(at + 32);
    CHECK(reports == before + 3 && touchWorkerNextWake() == at + 48);
    serviceTouch(at + 48);
    contact = {};
    serviceTouch(at + 64); // A held contact is polled even if the release IRQ is missed.
    CHECK(reports == before + 5 && touchWorkerNextWake() == UINT64_MAX && !irqPending);
    touchMaintain();
    CHECK(events.size() == 5);
    CHECK(events[0].kind == InputKind::touch_down && events[1].kind == InputKind::touch_move);
    CHECK(events[2].kind == InputKind::touch_up && events[3].kind == InputKind::touch_down);
    CHECK(events[3].x == 65 && events[4].kind == InputKind::touch_up);
}

static void checkFirstGesture() {
    using flint::InputKind;
    contact = {};
    CHECK(touchWorkerBegin());
    serviceTouch(touchWorkerNextWake());
    const auto readyAt = touchWorkerNextWake();
    serviceTouch(readyAt); // Initial idle read before Core launches its first runtime.
    CHECK(touchReady() && touchWorkerNextWake() == UINT64_MAX);
    generation = 1;
    CHECK(touchBegin());
    touchMaintain();
    CHECK(events.empty());

    auto at = readyAt + 500;
    const auto report = [&](std::array<uint8_t, 5> data) {
        contact = data;
        if (touchWorkerNextWake() == UINT64_MAX)
            irq(irqContext);
        serviceTouch(at);
        at += 16;
    };
    const std::array<uint8_t, 5> down{1, 0, 119, 1, 12};
    report(down);
    report({1, 0x80, 119, 0, 90});
    report({});
    touchMaintain();
    CHECK(events.size() == 3);
    CHECK(events[0].kind == InputKind::touch_down && events[0].x == 268 && events[0].y == 120);
    CHECK(events[1].kind == InputKind::touch_move && events[1].x == 90);
    CHECK(events[2].kind == InputKind::touch_up && events[2].generation == generation);

    // Core::tick can change the runtime after the last drain, just before Core sleeps.
    CHECK(touchNextWake() == UINT64_MAX);
    ++generation;
    if (touchNextWake() == 0)
        touchMaintain();
    CHECK(touchNextWake() == UINT64_MAX);
    report(down);
    report({});
    touchMaintain();
    CHECK(events.size() == 5 && events[3].kind == InputKind::touch_down);
    CHECK(events[3].generation == generation && events[4].kind == InputKind::touch_up);
    events.clear();

    // Neither a held finger nor an invalid report proves the old contact ended.
    const std::array<uint8_t, 5> invalid{2, 0, 0, 0, 0};
    for (const auto &stale : {down, invalid}) {
        report(stale);
        ++generation;
        touchMaintain();
        report(down);
        report({});
        touchMaintain();
        CHECK(events.empty());
    }
    report(down);
    touchMaintain();
    CHECK(events.size() == 1 && events.back().kind == InputKind::touch_down);
    CHECK(events.back().generation == generation);
    report({});
    ++generation; // Release from the previous runtime cannot post an up to this one.
    touchMaintain();
    CHECK(events.size() == 1);
    checkIrqRate(at + 500);
}

int main() {
    const flint::modules::Cst816Config config{.sda = 11, .scl = 10, .reset = 13, .interrupt = 14};
    flint::modules::Cst816 driver;
    flint::modules::TouchSample sample;
    CHECK(driver.read(sample) == ESP_ERR_INVALID_STATE);
    CHECK(driver.begin(config, wake, &wakes) == ESP_OK);
    const int beginOperations = operation;
    irq(irqContext);
    CHECK(wakes == 1);
    contact = {1, 0x80, 239, 1, 23};
    CHECK(driver.read(sample) == ESP_OK && sample.down && sample.x == 239 && sample.y == 279);
    contact[1] = 0x40;
    CHECK(driver.read(sample) == ESP_OK && !sample.down);
    contact[0] = 0;
    contact[1] = 0;
    CHECK(driver.read(sample) == ESP_OK && !sample.down);
    contact[0] = 2;
    CHECK(driver.read(sample) == ESP_ERR_INVALID_RESPONSE && !sample.down);
    contact[0] = 1;
    contact[1] = 0xc0;
    CHECK(driver.read(sample) == ESP_ERR_INVALID_RESPONSE);
    contact[0] = 0;
    CHECK(driver.read(sample) == ESP_OK && !sample.down);
    driver.stop();
    driver.stop();
    CHECK(!buses && !devices && !handlers);
    for (int n = 1; n <= beginOperations; ++n) {
        operation = 0;
        failAt = n;
        CHECK(driver.begin(config, wake, &wakes) == ESP_ERR_TIMEOUT);
        CHECK(!driver.ready() && !buses && !devices && !handlers);
    }
    failAt = 0;
    chip = 0;
    CHECK(driver.begin(config, wake, &wakes) == ESP_ERR_NOT_SUPPORTED);
    CHECK(!buses && !devices && !handlers);
    chip = 0xb5;
    auto shared = reinterpret_cast<void *>(uintptr_t(1));
    CHECK(driver.begin(config, wake, &wakes, shared) == ESP_OK && !buses);
    driver.stop();
    CHECK(!buses && !devices && !handlers);
    CHECK(driver.beginAsync(config, wake, &wakes, shared, 1000) == ESP_OK);
    CHECK(!driver.ready() && driver.nextInitWake() == 1010);
    CHECK(driver.maintainInit(1009) == ESP_ERR_INVALID_STATE);
    CHECK(driver.maintainInit(1010) == ESP_OK && !driver.ready());
    CHECK(driver.nextInitWake() == 1210);
    CHECK(driver.maintainInit(1209) == ESP_ERR_INVALID_STATE);
    CHECK(driver.maintainInit(1210) == ESP_OK && driver.ready());
    CHECK(driver.nextInitWake() == UINT64_MAX);
    driver.stop();
    auto invalid = config;
    invalid.scl = invalid.sda;
    CHECK(driver.begin(invalid, wake, &wakes) == ESP_ERR_INVALID_ARG);
    checkFirstGesture();
    puts(
        "CST816 raw reports, IRQ dispatch, bounded I2C and partial initialization cleanup: passed");
}
