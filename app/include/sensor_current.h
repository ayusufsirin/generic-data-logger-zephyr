#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct current_sensor_config {
    float zero_mv;
    float sensitivity_mv_per_a;
    float adc_input_multiplier;
};

void current_sensor_acs758_default_config(struct current_sensor_config *cfg);
void current_sensor_acs758_set_zero_mv(struct current_sensor_config *cfg, float zero_mv);
float current_sensor_acs758_from_adc_mv(int32_t adc_mv, const struct current_sensor_config *cfg);

#ifdef __cplusplus
}
#endif
