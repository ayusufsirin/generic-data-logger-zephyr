#pragma once

#include "power_sample.h"

#ifdef __cplusplus
extern "C" {
#endif

int uart_sink_init(void);
int uart_sink_write(const struct power_sample *sample);
int uart_sink_flush(void);

#ifdef __cplusplus
}
#endif
