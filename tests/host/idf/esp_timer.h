#pragma once
#include <chrono>
#include <cstdint>
#if defined(FLINT_BUTTON_TEST_CLOCK)
extern int64_t buttonClock;
inline int64_t esp_timer_get_time() {
    return buttonClock;
}
#elif defined(FLINT_USB_TEST_CLOCK)
extern int64_t usbTestClock;
inline int64_t esp_timer_get_time() { return usbTestClock; }
#else
inline int64_t esp_timer_get_time() {
    return std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

#endif
