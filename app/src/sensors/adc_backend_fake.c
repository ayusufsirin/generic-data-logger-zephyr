#include "adc_backend.h"

#include <errno.h>
#include <stdint.h>
#include <zephyr/kernel.h>

static uint32_t fake_counter;

int adc_backend_init(void)
{
    fake_counter = 0;
    return 0;
}

int adc_backend_read_mv(enum power_logger_adc_input input, int32_t *mv)
{
    if (mv == NULL) {
        return -EINVAL;
    }

    fake_counter++;

    /*
     * Default hardware model:
     * - ACS758 output has a 10k/10k divider before the ADC.
     * - ACS758 zero is about 600 mV at the sensor output, so ADC sees ~300 mV.
     * - Battery divider 100k/10k gives ~1.52 V at ADC for a 16.7 V pack.
     */
    switch (input) {
    case POWER_LOGGER_ADC_CURRENT: {
        const int32_t base_mv = 300;
        const int32_t waveform_mv = (int32_t)((fake_counter / 10U) % 80U);
        *mv = base_mv + waveform_mv;
        return 0;
    }
    case POWER_LOGGER_ADC_VOLTAGE: {
        const int32_t base_mv = 1520;
        const int32_t sag_mv = (int32_t)((fake_counter / 50U) % 20U);
        *mv = base_mv - sag_mv;
        return 0;
    }
    default:
        return -EINVAL;
    }
}
