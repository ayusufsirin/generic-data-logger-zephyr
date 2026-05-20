#include "sampler.h"
#include "sample_dispatcher.h"

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/util.h>

LOG_MODULE_REGISTER(power_logger_main, LOG_LEVEL_INF);

int main(void)
{
    struct sampler_context sampler;

    LOG_INF("Generic Data Logger boot");
    LOG_INF("sample_period_ms=%d fake_adc=%d real_adc=%d",
            CONFIG_POWER_LOGGER_SAMPLE_PERIOD_MS,
            IS_ENABLED(CONFIG_POWER_LOGGER_FAKE_ADC),
            IS_ENABLED(CONFIG_POWER_LOGGER_REAL_ADC));

    int ret = sampler_init(&sampler);
    if (ret < 0) {
        LOG_ERR("sampler_init failed: %d", ret);
        return 0;
    }

    if (IS_ENABLED(CONFIG_POWER_LOGGER_ENABLE_ZERO_CALIBRATION)) {
        LOG_INF("Keep motor/ESC idle: starting current zero calibration");
        ret = sampler_calibrate_current_zero(&sampler);
        if (ret < 0) {
            LOG_ERR("current zero calibration failed: %d", ret);
            return 0;
        }
    }

    ret = sample_dispatcher_init();
    if (ret < 0) {
        LOG_ERR("sample_dispatcher_init failed: %d", ret);
        return 0;
    }

    while (true) {
        struct power_sample sample;

        ret = sampler_sample_once(&sampler, &sample);
        if (ret < 0) {
            LOG_ERR("sample_once failed: %d", ret);
        } else {
            ret = sample_dispatcher_dispatch(&sample);
            if (ret < 0) {
                LOG_WRN("sample dispatch returned error: %d", ret);
            }
        }

        k_msleep(CONFIG_POWER_LOGGER_SAMPLE_PERIOD_MS);
    }

    return 0;
}
