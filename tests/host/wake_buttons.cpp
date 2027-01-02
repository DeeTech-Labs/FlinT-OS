#include "core/bridge.h"
#include "display/idle.h"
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
bool pressed[2]{}, failIrq{}, failSample{};
bool panelOn{true}, dimmed{}, failUndim{}, recovery{};
uint64_t generation = 7;
flint::Error nextError{};
flint::firmware::DisplayIdle idle([] { return true; });
unsigned wakes{};
void (*irq[2])(void *){};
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
    CHECK(pin == 40 || pin == 0);
    if (pin == 40 && failSample)
        return -1;
    return pressed[pin == 0] ? 0 : 1;
}
esp_err_t gpio_install_isr_service(int) {
    return ESP_ERR_INVALID_STATE; // Shared GPIO ISR service already installed.
}
esp_err_t gpio_isr_handler_add(gpio_num_t pin, void (*handler)(void *), void *) {
    CHECK(pin == 40 || pin == 0);
    irq[pin == 0] = handler;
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
    return generation;
}
flint::Error corePostInput(flint::InputEvent event) {
    if (!idle.accepts(event))
        return flint::Error::cancelled;
    if (nextError != flint::Error::ok) {
        const auto error = nextError;
        nextError = flint::Error::ok;
        return error;
    }
    events.push_back(event);
    return flint::Error::ok;
}

// Only the physical panel is simulated. Use the same idle policy and button
// adapter as the Core task, including the transition back to active input.
bool displayDim(unsigned step) {
    if (failUndim && dimmed && !step) {
        failUndim = panelOn = false;
        return false;
    }
    dimmed = step != 0;
    return true;
}
unsigned displayNextDimStep() {
    return dimmed ? DisplayDimSteps + 1 : 1;
}
bool displayVisible() {
    return panelOn;
}
bool displayOff() {
    panelOn = false;
    return true;
}
bool displayInRecovery() {
    return recovery;
}
static void advance(int ms) {
    buttonClock += ms * 1000;
    deviceHardwareMaintain();
}
static bool render(bool prompt = false) {
    return idle.render(false, buttonClock / 1000, 5, true, deviceButtonsBusy(), prompt);
}
static void present() {
    CHECK(!idle.visible());
    dimmed = false;
    panelOn = true;
    idle.presented(buttonClock / 1000);
    CHECK(idle.visible());
    deviceSyncButtons();
}

static void safeStartTests() {
    const auto run = [](int release, int press, int up, int fault = -1, bool visible = true,
                         bool hidden = true) {
        int ms = 0, prompts = 0, hides = 0;
        pressed[0] = release != 0;
        const auto initial = deviceStartupPower();
        const auto result = flint::hardware::confirmSafeStart(
            initial,
            [&] {
                pressed[0] = ms < release || (ms >= press && ms < up);
                failSample = ms == fault;
                return deviceStartupPower();
            },
            [&] {
                ++prompts;
                return visible;
            },
            [&] { return uint64_t(ms); }, [&] { ++ms; },
            [&] {
                ++hides;
                return hidden;
            });
        CHECK(ms <= 5000 && prompts <= 1);
        CHECK(hides == (visible ? prompts : 0));
        if (release <= 0 || !fault)
            CHECK(!prompts);
        if (release <= 0 || !visible || !fault)
            CHECK(!ms);
        failSample = false;
        deviceSyncButtons();
        deviceButtonsInterrupt();
        advance(30);
        advance(1000);
        pressed[0] = false;
        deviceButtonsInterrupt();
        advance(30);
        CHECK(events.empty() && !deviceButtonsBusy());
        return result;
    };
    CHECK(!run(0, 200, 400));
    CHECK(!run(-1, 200, 400)); // PWR released while the panel started.
    CHECK(!run(100, 200, 400, -1, true, false));
    CHECK(!run(5001, 6000, 7000));
    CHECK(!run(100, 6000, 7000));
    CHECK(!run(100, 129, 400));
    CHECK(run(100, 131, 211));
    CHECK(!run(100, 200, 279));
    CHECK(run(100, 200, 1000));
    CHECK(!run(100, 200, 1001));
    CHECK(run(100, 4800, 4969));
    CHECK(!run(100, 4800, 4970));
    CHECK(!run(100, 200, 400, -1, false));
    for (int fault : {0, 110, 215, 310, 412})
        CHECK(!run(100, 200, 400, fault));
    // New calls cannot complete a previous, interrupted gesture.
    CHECK(!run(100, 4900, 5300));
    CHECK(!run(100, 6000, 7000));
    CHECK(run(100, 200, 400));
}

int main(int argc, char **) {
    failIrq = argc > 1;
    deviceHardwareBegin();
    CHECK(devicePowerWakeReady() == !failIrq);
    if (failIrq) {
        CHECK(deviceStartupPower() == flint::hardware::PowerSample::invalid);
        CHECK(deviceHardwareNextWake() == UINT64_MAX);
        return 0;
    }
    using namespace flint;
    CHECK(irq[0] && irq[1] && deviceHardwareNextWake() == 30);
    advance(30);
    CHECK(!deviceButtonsBusy());
    safeStartTests();
    for (int id : {1, 2}) {
        const auto edge = [&](bool down) {
            pressed[id - 1] = down;
            const auto before = wakes;
            irq[id - 1](nullptr);
            CHECK(wakes == before + 1);
            deviceButtonsInterrupt();
            CHECK(deviceButtonsBusy());
        };
        const auto change = [&](bool down) {
            edge(down);
            advance(29);
            CHECK(deviceHardwareNextWake() == uint64_t(buttonClock / 1000 + 1));
            advance(1);
        };
        const auto pair = [&] {
            CHECK(events.size() == 2 && events.front().kind == InputKind::press &&
                events.back().kind == InputKind::release);
            for (const auto &event : events)
                CHECK(event.value == id && event.generation == generation);
            CHECK(!deviceButtonsBusy());
            events.clear();
        };

        // An accepted press loses its hold and pending release across Recovery.
        // Keep physical debounce so releasing after a successful frame is inert.
        for (bool queued : {false, true}) {
            change(true);
            CHECK(events.size() == 1 && events.front().kind == InputKind::press);
            if (queued) {
                nextError = Error::quota_exceeded;
                change(false);
            }
            CHECK(deviceHardwareNextWake() == uint64_t(buttonClock / 1000 + (queued ? 10 : 1000)));
            recovery = true;
            idle.presented(buttonClock / 1000, deviceCancelButtons);
            CHECK(deviceHardwareNextWake() == UINT64_MAX && !render());
            CHECK(idle.touchMode() == TouchMode::blocked && idle.nextWake() == UINT64_MAX);
            recovery = false;
            idle.presented(buttonClock / 1000, deviceCancelButtons);
            deviceSyncButtons();
            advance(1200);
            if (!queued)
                change(false);
            CHECK(events.size() == 1 && !deviceButtonsBusy());
            events.clear();
            change(true);
            change(false);
            pair();
        }

        // Of the two keys only PWR wakes a dark panel. Neither key leaks a hold or release,
        // even if a prompt wakes the panel before debounce completes.
        for (bool pending : {false, true}) {
            CHECK(!render());
            advance(5000);
            CHECK(!render() && idle.touchMode() == TouchMode::wakeOnly);
            CHECK(!idle.accepts({InputKind::release, id}));
            CHECK(idle.accepts({InputKind::touch_cancel}));
            if (pending)
                edge(true);
            else
                change(true);
            const bool wake = render();
            CHECK(wake == (!pending && id == 1));
            if (!wake)
                CHECK(render(true));
            CHECK(idle.touchMode() == TouchMode::blocked);
            present();
            CHECK(idle.touchMode() == TouchMode::active);
            advance(2000);
            change(false);
            CHECK(events.empty() && !deviceButtonsBusy());
        }

        // A simultaneous double tap and key press share a single wake.
        CHECK(!render());
        advance(5000);
        CHECK(!render() && idle.touchMode() == TouchMode::wakeOnly);
        change(true);
        idle.doubleTap();
        CHECK(render() && idle.touchMode() == TouchMode::blocked);
        present();
        change(false);
        CHECK(!render() && events.empty() && !deviceButtonsBusy());

        const auto pressDimmed = [&](bool fail) {
            CHECK(!render());
            advance(3000);
            CHECK(!render() && idle.visible() && dimmed);
            change(true);
            CHECK(events.size() == 1 && events.front().kind == InputKind::press);
            failUndim = fail;
            CHECK(render() == fail && !failUndim);
            CHECK(idle.visible() == !fail);
        };
        pressDimmed(false);
        change(false);
        pair();

        pressDimmed(true);
        present(); // Still held when the repaint succeeds.
        change(false);
        pair();

        pressDimmed(true);
        edge(false); // Release debounce straddles the repaint.
        present();
        advance(30);
        pair();

        pressDimmed(true);
        change(false); // Release before the repaint.
        pair();
        present();

        pressDimmed(true);
        nextError = Error::quota_exceeded;
        change(false);
        CHECK(events.size() == 1 && deviceHardwareNextWake() == uint64_t(buttonClock / 1000 + 10));
        edge(true); // A second press began while dark. Preserve only the old release retry.
        present();
        advance(10);
        advance(1000);
        change(false);
        pair();

        pressDimmed(true);
        present();
        advance(1000);
        change(false);
        CHECK(events.size() == 3 && events[1].kind == InputKind::hold &&
            events[2].kind == InputKind::release && !deviceButtonsBusy());
        events.clear();

        pressDimmed(true);
        ++generation;
        present();
        advance(2000);
        change(false);
        CHECK(events.size() == 1 && !deviceButtonsBusy());
        events.clear();
    }
}
