#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "power_sample.h"
#include "motion_sample.h"

#ifdef __cplusplus
extern "C" {
#endif

int storage_sink_init(void);
int storage_sink_wait_startup(void);
int storage_sink_pause(void);
int storage_sink_resume(void);
int storage_sink_write(const struct power_sample *sample);
int storage_sink_flush(void);
int storage_sink_write_motion(const struct motion_sample *sample);

struct storage_sink_status {
	bool ready;
	bool mounted;
	bool file_open;
    bool paused;
	uint32_t samples_written;
    uint32_t samples_synced, not_recording, queue_high_water, write_errors, close_errors;
    uint32_t failed_records, uncommitted, queue_used;
	uint32_t queue_drops;
	int last_error;
};

int storage_sink_get_status(struct storage_sink_status *status);

#ifdef __cplusplus
}
#endif
