#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "power_sample.h"
#include "motion_sample.h"

#ifdef __cplusplus
extern "C" {
#endif

int mqtt_sink_init(void);
int mqtt_sink_write(const struct power_sample *sample);
int mqtt_sink_flush(void);
int mqtt_sink_write_motion(const struct motion_sample *sample);

struct mqtt_sink_status {
	bool connected;
	uint32_t published_samples;
	uint32_t queue_drops;
	int last_error;
};

int mqtt_sink_get_status(struct mqtt_sink_status *status);

#ifdef __cplusplus
}
#endif
