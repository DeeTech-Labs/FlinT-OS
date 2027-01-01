#include "pwm_backlight.h"
namespace flint::modules {
esp_err_t PwmBacklight::set(unsigned percent) {
    if (percent > 100)
        return ESP_ERR_INVALID_ARG;
    return output_.set((percent * hardware::PwmOutput::PeriodTicks + 50) / 100);
}
} // namespace flint::modules
