#include "adc_backend.h"

#include <errno.h>
#include <stdint.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/adc.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(power_logger_adc, LOG_LEVEL_INF);

#define USER_NODE DT_PATH(zephyr_user)

#if !DT_NODE_EXISTS(USER_NODE)
#error "CONFIG_POWER_LOGGER_REAL_ADC requires a zephyr,user devicetree node with named io-channels"
#endif

static const struct adc_dt_spec current_adc = ADC_DT_SPEC_GET_BY_NAME(USER_NODE, current);
static const struct adc_dt_spec voltage_adc = ADC_DT_SPEC_GET_BY_NAME(USER_NODE, voltage);

static int setup_channel(const struct adc_dt_spec *spec, const char *name)
{
    if (!adc_is_ready_dt(spec)) {
        LOG_ERR("ADC device for %s is not ready", name);
        return -ENODEV;
    }

    int ret = adc_channel_setup_dt(spec);
    if (ret < 0) {
        LOG_ERR("adc_channel_setup_dt(%s) failed: %d", name, ret);
        return ret;
    }

    return 0;
}

int adc_backend_init(void)
{
    int ret;

    ret = setup_channel(&current_adc, "current");
    if (ret < 0) {
        return ret;
    }

    ret = setup_channel(&voltage_adc, "voltage");
    if (ret < 0) {
        return ret;
    }

    return 0;
}

static int read_one_mv(const struct adc_dt_spec *spec, int32_t *mv)
{
    int16_t raw = 0;
    struct adc_sequence sequence = {
        .buffer = &raw,
        .buffer_size = sizeof(raw),
    };

    int ret = adc_sequence_init_dt(spec, &sequence);
    if (ret < 0) {
        return ret;
    }

    ret = adc_read_dt(spec, &sequence);
    if (ret < 0) {
        return ret;
    }

    int32_t val_mv = raw;
    ret = adc_raw_to_millivolts_dt(spec, &val_mv);
    if (ret < 0) {
        return ret;
    }

    *mv = val_mv;
    return 0;
}

int adc_backend_read_mv(enum power_logger_adc_input input, int32_t *mv)
{
    if (mv == NULL) {
        return -EINVAL;
    }

    switch (input) {
    case POWER_LOGGER_ADC_CURRENT:
        return read_one_mv(&current_adc, mv);
    case POWER_LOGGER_ADC_VOLTAGE:
        return read_one_mv(&voltage_adc, mv);
    default:
        return -EINVAL;
    }
}
