#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "power_sample.h"
#include "motion_sample.h"

#ifdef __cplusplus
extern "C" {
#endif

enum storage_recording_state {
	STORAGE_RECORDING_RUNNING = 0,
	STORAGE_RECORDING_STOPPING,
	STORAGE_RECORDING_ROTATING,
	STORAGE_RECORDING_STOPPED,
};

int storage_sink_init(void);
int storage_sink_wait_startup(void);
int storage_sink_pause(void);
int storage_sink_resume(void);
int storage_sink_rotate(void);
int storage_sink_write(const struct power_sample *sample);
int storage_sink_flush(void);
int storage_sink_write_motion(const struct motion_sample *sample);

struct storage_sink_status {
	bool ready;
	bool mounted;
	bool file_open;
	bool paused;
	enum storage_recording_state state;
	uint32_t samples_written;
	uint32_t samples_synced, not_recording, queue_high_water, write_errors, close_errors;
	uint32_t failed_records, uncommitted, queue_used;
	uint32_t queue_drops;
	int last_error;
	uint64_t free_bytes;
	uint64_t total_bytes;
	char motion_file[32];
	char power_file[32];
};

static inline const char *storage_recording_state_str(enum storage_recording_state state)
{
	switch (state) {
	case STORAGE_RECORDING_RUNNING:
		return "running";
	case STORAGE_RECORDING_STOPPING:
		return "stopping";
	case STORAGE_RECORDING_ROTATING:
		return "rotating";
	case STORAGE_RECORDING_STOPPED:
		return "stopped";
	default:
		return "unknown";
	}
}

int storage_sink_get_status(struct storage_sink_status *status);

#ifdef __cplusplus
}
#endif
