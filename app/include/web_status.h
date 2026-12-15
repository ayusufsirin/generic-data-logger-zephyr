#pragma once

#include "power_sample.h"
#include "motion_sample.h"

#ifdef __cplusplus
extern "C" {
#endif

int web_status_init(void);
int web_status_update(const struct power_sample *sample);
int web_status_flush(void);
int web_status_update_motion(const struct motion_sample *sample);

#ifdef __cplusplus
}
#endif
