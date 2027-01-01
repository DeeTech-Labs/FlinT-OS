#include "core/bridge.h"
#include "driver/gpio.h"
#include "freertos/task.h"
#include "hardware/peripherals.h"
#include <cstdlib>
#include <stdexcept>
#include <vector>

#define CHECK(condition)                                                                           \
    do {                                                                                           \
        if (!(condition))                                                                          \
            throw std::runtime_error(#condition);                                                  \
    } while (false)

int64_t buttonClock{};
namespace {
bool pressed{}, failIrq{};
unsigned wakes{};
void (*irq)(void *){};
std::vector<flint::InputEvent> events;
} // namespace
TaskHandle_t xTaskGetCurrentTaskHandle() {
    return &wakes;
}
BaseType_t xTaskNotifyFromISR(TaskHandle_t task, uint32_t bits, int action, BaseType_t *) {
    CHECK(task == &wakes && bits == CoreWakeButtons && action == eSetBits);
    ++wakes;
    return pdTRUE;
}
esp_err_t gpio_config(const gpio_config_t *) {
    return ESP_OK;
}
esp_err_t gpio_set_level(int pin, int level) {
    CHECK(pin == 41 && level == 1);
    return ESP_OK;
}
int gpio_get_level(int pin) {
    return pin == 40 && pressed ? 0 : 1;
}
esp_err_t gpio_install_isr_service(int) {
    return ESP_ERR_INVALID_STATE; // Shared GPIO ISR service already installed.
}
esp_err_t gpio_isr_handler_add(gpio_num_t pin, void (*handler)(void *), void *) {
    if (pin == 40)
        irq = handler;
    return ESP_OK;
}
esp_err_t gpio_set_intr_type(gpio_num_t, int type) {
    CHECK(type == GPIO_INTR_ANYEDGE);
    return ESP_OK;
}
esp_err_t gpio_intr_enable(gpio_num_t pin) {
    return pin == 40 && failIrq ? ESP_FAIL : ESP_OK;
}
uint64_t coreRuntimeGeneration() {
    return 7;
}
flint::Error corePostInput(flint::InputEvent event) {
    events.push_back(event);
    return events.size() == 1 ? flint::Error::cancelled : flint::Error::ok;
}

int main(int argc, char **) {
    failIrq = argc > 1;
    deviceHardwareBegin();
    CHECK(devicePowerWakeReady() == !failIrq);
    if (failIrq) {
        CHECK(deviceHardwareNextWake() == UINT64_MAX);
        return 0;
    }
    CHECK(irq && deviceHardwareNextWake() == 30);
    buttonClock = 30000;
    deviceHardwareMaintain();
    CHECK(!deviceButtonsBusy());
    const auto change = [](bool down) {
        pressed = down;
        const auto before = wakes;
        irq(nullptr);
        CHECK(wakes == before + 1);
        deviceButtonsInterrupt();
        CHECK(deviceButtonsBusy());
        buttonClock += 29000;
        deviceHardwareMaintain();
        CHECK(deviceHardwareNextWake() == uint64_t(buttonClock / 1000 + 1));
        buttonClock += 1000;
        deviceHardwareMaintain();
    };
    change(true);
    CHECK(events.size() == 1 && events[0].kind == flint::InputKind::press && events[0].value == 1);
    CHECK(deviceHardwareNextWake() == UINT64_MAX);
    deviceDiscardHeldButtons();
    buttonClock += 2000000;
    deviceHardwareMaintain();
    change(false);
    CHECK(events.size() == 1 && !deviceButtonsBusy());
    pressed = true;
    deviceButtonsInterrupt();
    deviceDiscardHeldButtons(); // Pairing woke the panel before the pending press settled.
    change(false);
    CHECK(events.size() == 1);
    change(true);
    change(false);
    CHECK(events.size() == 3 && events[1].kind == flint::InputKind::press &&
        events[2].kind == flint::InputKind::release);
}
