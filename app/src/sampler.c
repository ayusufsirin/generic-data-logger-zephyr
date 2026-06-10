#include "sampler.h"

#include "adc_backend.h"

#include <errno.h>
#include <stdint.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(power_logger_sampler, LOG_LEVEL_INF);

int sampler_init(struct sampler_context *ctx)
{
    if (ctx == NULL) {
        return -EINVAL;
    }

    current_sensor_acs758_default_config(&ctx->current_cfg);
    voltage_divider_default_config(&ctx->voltage_cfg);
    energy_meter_init(&ctx->energy);

    return adc_backend_init();
}

int sampler_calibrate_current_zero(struct sampler_context *ctx)
{
    if (ctx == NULL) {
        return -EINVAL;
    }

    int64_t sum_mv = 0;

    for (int i = 0; i < CONFIG_POWER_LOGGER_ZERO_CALIBRATION_SAMPLES; i++) {
        int32_t adc_mv = 0;
        int ret = adc_backend_read_mv(POWER_LOGGER_ADC_CURRENT, &adc_mv);
        if (ret < 0) {
            return ret;
        }

        sum_mv += adc_mv;
        k_msleep(CONFIG_POWER_LOGGER_ZERO_CALIBRATION_DELAY_MS);
    }

    const float avg_adc_mv =
        (float)sum_mv / (float)CONFIG_POWER_LOGGER_ZERO_CALIBRATION_SAMPLES;
    const float sensor_zero_mv = avg_adc_mv * ctx->current_cfg.adc_input_multiplier;

    current_sensor_acs758_set_zero_mv(&ctx->current_cfg, sensor_zero_mv);

    LOG_INF("Current zero calibrated: ADC=%ld mV, sensor=%ld mV",
            (long)(avg_adc_mv + 0.5f), (long)(sensor_zero_mv + 0.5f));

    return 0;
}

int sampler_sample_once(struct sampler_context *ctx, struct power_sample *sample)
{
    if ((ctx == NULL) || (sample == NULL)) {
        return -EINVAL;
    }

    int ret;
    int64_t current_mv_sum = 0;
    int64_t voltage_mv_sum = 0;

    for (int i = 0; i < CONFIG_POWER_LOGGER_ADC_OVERSAMPLE_COUNT; i++) {
        int32_t current_mv = 0;
        int32_t voltage_mv = 0;

        ret = adc_backend_read_mv(POWER_LOGGER_ADC_CURRENT, &current_mv);
        if (ret < 0) {
            return ret;
        }

        ret = adc_backend_read_mv(POWER_LOGGER_ADC_VOLTAGE, &voltage_mv);
        if (ret < 0) {
            return ret;
        }

        current_mv_sum += current_mv;
        voltage_mv_sum += voltage_mv;
    }

    int32_t avg_current_mv = current_mv_sum / CONFIG_POWER_LOGGER_ADC_OVERSAMPLE_COUNT;
    int32_t avg_voltage_mv = voltage_mv_sum / CONFIG_POWER_LOGGER_ADC_OVERSAMPLE_COUNT;

    sample->time_ms = k_uptime_get();
    sample->raw_current_mv = avg_current_mv;
    sample->raw_voltage_mv = avg_voltage_mv;

    sample->current_a = current_sensor_acs758_from_adc_mv(avg_current_mv, &ctx->current_cfg);
    sample->voltage_v = voltage_divider_from_adc_mv(avg_voltage_mv, &ctx->voltage_cfg);
    sample->power_w = sample->voltage_v * sample->current_a;

    energy_meter_update(&ctx->energy, sample);

    return 0;
}
