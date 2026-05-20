#include "uart_sink.h"

#include "format_utils.h"

#include <errno.h>
#include <stdio.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(power_logger_uart_sink, LOG_LEVEL_INF);

int uart_sink_init(void)
{
    LOG_INF("UART sink enabled");
    return 0;
}

int uart_sink_write(const struct power_sample *sample)
{
    if (sample == NULL) {
        return -EINVAL;
    }

    char v[24];
    char i[24];
    char p[24];
    char mah[24];
    char wh[24];

    format_float_3(v, sizeof(v), sample->voltage_v);
    format_float_3(i, sizeof(i), sample->current_a);
    format_float_3(p, sizeof(p), sample->power_w);
    format_float_3(mah, sizeof(mah), sample->mah);
    format_float_3(wh, sizeof(wh), sample->wh);

    LOG_INF("t=%llu ms V=%s V I=%s A P=%s W mAh=%s Wh=%s raw_i=%ld mV raw_v=%ld mV",
            sample->time_ms, v, i, p, mah, wh,
            (long)sample->raw_current_mv, (long)sample->raw_voltage_mv);

    return 0;
}

int uart_sink_flush(void)
{
    return 0;
}
