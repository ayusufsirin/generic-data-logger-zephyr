#pragma once

#include "power_sample.h"

#ifdef __cplusplus
extern "C" {
#endif

int sample_dispatcher_init(void);
int sample_dispatcher_dispatch(const struct power_sample *sample);
int sample_dispatcher_flush(void);

#ifdef __cplusplus
}
#endif
