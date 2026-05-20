#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct voltage_divider_config {
    float r_top_ohm;
    float r_bottom_ohm;
};

void voltage_divider_default_config(struct voltage_divider_config *cfg);
float voltage_divider_from_adc_mv(int32_t adc_mv, const struct voltage_divider_config *cfg);
float voltage_divider_ratio(const struct voltage_divider_config *cfg);

#ifdef __cplusplus
}
#endif
