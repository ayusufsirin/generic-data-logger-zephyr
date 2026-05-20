#include "sensor_current.h"

#include <zephyr/kernel.h>

void current_sensor_acs758_default_config(struct current_sensor_config *cfg)
{
    cfg->zero_mv = (float)CONFIG_POWER_LOGGER_CURRENT_ZERO_MV;
    cfg->sensitivity_mv_per_a =
        (float)CONFIG_POWER_LOGGER_CURRENT_SENSITIVITY_UV_PER_A / 1000.0f;
    cfg->adc_input_multiplier =
        (float)CONFIG_POWER_LOGGER_CURRENT_OUTPUT_DIVIDER_MILLI / 1000.0f;
}

void current_sensor_acs758_set_zero_mv(struct current_sensor_config *cfg, float zero_mv)
{
    cfg->zero_mv = zero_mv;
}

float current_sensor_acs758_from_adc_mv(int32_t adc_mv, const struct current_sensor_config *cfg)
{
    const float sensor_output_mv = (float)adc_mv * cfg->adc_input_multiplier;
    return (sensor_output_mv - cfg->zero_mv) / cfg->sensitivity_mv_per_a;
}
