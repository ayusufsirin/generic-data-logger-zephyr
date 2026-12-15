#pragma once

#include "power_sample.h"
#include "motion_sample.h"

#ifdef __cplusplus
extern "C" {
#endif

#include <stdbool.h>
#include <zephyr/sys/atomic.h>

extern atomic_t power_logger_sinks_suspended;

int sample_dispatcher_init(void);
int sample_dispatcher_dispatch(const struct power_sample *sample);
int sample_dispatcher_flush(void);
int sample_dispatcher_dispatch_motion(const struct motion_sample *sample);

#ifdef __cplusplus
}
#endif
