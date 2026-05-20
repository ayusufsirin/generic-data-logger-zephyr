#include "sensor_voltage.h"

#include <zephyr/kernel.h>

void voltage_divider_default_config(struct voltage_divider_config *cfg)
{
    cfg->r_top_ohm = (float)CONFIG_POWER_LOGGER_VOLTAGE_R_TOP_OHM;
    cfg->r_bottom_ohm = (float)CONFIG_POWER_LOGGER_VOLTAGE_R_BOTTOM_OHM;
}

float voltage_divider_ratio(const struct voltage_divider_config *cfg)
{
    return (cfg->r_top_ohm + cfg->r_bottom_ohm) / cfg->r_bottom_ohm;
}

float voltage_divider_from_adc_mv(int32_t adc_mv, const struct voltage_divider_config *cfg)
{
    return ((float)adc_mv / 1000.0f) * voltage_divider_ratio(cfg);
}
