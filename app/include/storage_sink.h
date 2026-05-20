#pragma once

#include "power_sample.h"

#ifdef __cplusplus
extern "C" {
#endif

int storage_sink_init(void);
int storage_sink_write(const struct power_sample *sample);
int storage_sink_flush(void);

#ifdef __cplusplus
}
#endif
