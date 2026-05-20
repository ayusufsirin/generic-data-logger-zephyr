#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum power_logger_adc_input {
    POWER_LOGGER_ADC_CURRENT = 0,
    POWER_LOGGER_ADC_VOLTAGE = 1,
};

int adc_backend_init(void);
int adc_backend_read_mv(enum power_logger_adc_input input, int32_t *mv);

#ifdef __cplusplus
}
#endif
