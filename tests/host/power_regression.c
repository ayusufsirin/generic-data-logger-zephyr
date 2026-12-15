#include "adc_backend.h"
#include "format_utils.h"
#include "sampler.h"
#include <zephyr/kernel.h>
#include <assert.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static int64_t now_ms;
static int32_t current_mv = 300, voltage_mv = 1000;
static unsigned current_reads, voltage_reads;
static int backend_error;

int64_t k_uptime_get(void) { return now_ms; }
int32_t k_msleep(int32_t ms) { now_ms += ms; return 0; }
int adc_backend_init(void) { return 0; }
int adc_backend_read_mv(enum power_logger_adc_input input, int32_t *mv)
{
    if (backend_error) return backend_error;
    if (input == POWER_LOGGER_ADC_CURRENT) {
        ++current_reads;
        *mv = current_mv;
    } else if (input == POWER_LOGGER_ADC_VOLTAGE) {
        ++voltage_reads;
        *mv = voltage_mv;
    } else {
        return -EINVAL;
    }
    return 0;
}

static void near(float actual, float expected)
{
    assert(fabsf(actual - expected) < 0.001f);
}

int main(void)
{
    struct sampler_context ctx;
    struct power_sample sample = {0};
    char buf[24];

    assert(sampler_init(NULL) == -EINVAL);
    assert(sampler_init(&ctx) == 0);
    near(ctx.current_cfg.zero_mv, 600.0f);
    near(ctx.current_cfg.sensitivity_mv_per_a, 40.0f);
    near(ctx.current_cfg.adc_input_multiplier, 2.0f);
    near(voltage_divider_ratio(&ctx.voltage_cfg), 11.0f);
    near(current_sensor_acs758_from_adc_mv(200, &ctx.current_cfg), -5.0f);
    near(current_sensor_acs758_from_adc_mv(400, &ctx.current_cfg), 5.0f);
    near(voltage_divider_from_adc_mv(1000, &ctx.voltage_cfg), 11.0f);

    current_mv = 330;
    assert(sampler_calibrate_current_zero(NULL) == -EINVAL);
    assert(sampler_calibrate_current_zero(&ctx) == 0);
    assert(current_reads == CONFIG_POWER_LOGGER_ZERO_CALIBRATION_SAMPLES);
    assert(now_ms == CONFIG_POWER_LOGGER_ZERO_CALIBRATION_SAMPLES *
                     CONFIG_POWER_LOGGER_ZERO_CALIBRATION_DELAY_MS);
    near(ctx.current_cfg.zero_mv, 660.0f);
    near(current_sensor_acs758_from_adc_mv(330, &ctx.current_cfg), 0.0f);

    current_mv = 430;
    current_reads = voltage_reads = 0;
    now_ms = 1000;
    assert(sampler_sample_once(NULL, &sample) == -EINVAL);
    assert(sampler_sample_once(&ctx, NULL) == -EINVAL);
    assert(sampler_sample_once(&ctx, &sample) == 0);
    assert(current_reads == CONFIG_POWER_LOGGER_ADC_OVERSAMPLE_COUNT);
    assert(voltage_reads == CONFIG_POWER_LOGGER_ADC_OVERSAMPLE_COUNT);
    assert(sample.time_ms == 1000 && sample.raw_current_mv == 430 &&
           sample.raw_voltage_mv == 1000);
    near(sample.current_a, 5.0f);
    near(sample.voltage_v, 11.0f);
    near(sample.power_w, 55.0f);
    near(sample.mah, 0.0f);
    near(sample.wh, 0.0f);

    now_ms += 3600;
    assert(sampler_sample_once(&ctx, &sample) == 0);
    near(sample.mah, 5.0f);
    near(sample.wh, 0.055f);
    current_mv = 230;
    now_ms += 3600;
    assert(sampler_sample_once(&ctx, &sample) == 0);
    near(sample.current_a, -5.0f);
    near(sample.mah, 0.0f);
    near(sample.wh, 0.0f);

    energy_meter_init(&ctx.energy);
    current_mv = 430;
    now_ms += 3600;
    assert(sampler_sample_once(&ctx, &sample) == 0);
    near(sample.mah, 0.0f);
    near(sample.wh, 0.0f);
    backend_error = -EIO;
    assert(sampler_sample_once(&ctx, &sample) == -EIO);
    assert(sampler_calibrate_current_zero(&ctx) == -EIO);
    near(ctx.current_cfg.zero_mv, 660.0f);

    assert(format_float_3(buf, sizeof(buf), 12.3456f) == 6);
    assert(strcmp(buf, "12.346") == 0);
    assert(format_float_3(buf, sizeof(buf), -0.125f) == 6);
    assert(strcmp(buf, "-0.125") == 0);
    assert(format_float_3(buf, sizeof(buf), 0.0f) == 5);
    assert(strcmp(buf, "0.000") == 0);
    puts("PASS: production power conversion, calibration, sampling, energy and formatting (host shim)");
    return 0;
}
