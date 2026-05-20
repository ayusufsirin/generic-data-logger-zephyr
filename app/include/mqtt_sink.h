#pragma once

#include "power_sample.h"

#ifdef __cplusplus
extern "C" {
#endif

int mqtt_sink_init(void);
int mqtt_sink_write(const struct power_sample *sample);
int mqtt_sink_flush(void);

#ifdef __cplusplus
}
#endif
