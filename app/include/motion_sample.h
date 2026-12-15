#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

/* Each vector is in milli-SI units (magnetometer: milli-microtesla).
 * Times are host read completion times, not hardware synchronization. */
enum motion_group_id {
    MOTION_MPU_ACCEL, MOTION_MPU_GYRO, MOTION_LSM_ACCEL,
    MOTION_LSM_MAG, MOTION_ADXL_ACCEL, MOTION_GROUP_COUNT
};
struct motion_group {
    uint64_t time_ms;
    int32_t xyz[3];
};
struct motion_sample {
    uint64_t time_ms;
    uint32_t sequence;
    uint32_t enabled;
    uint32_t valid;
    struct motion_group groups[MOTION_GROUP_COUNT];
};
#define MOTION_BIT(id) (1U << (id))
#define MOTION_CSV_MAX 512
#define MOTION_JSON_MAX 1024
int motion_format_csv(char *buf, size_t size, const struct motion_sample *sample);
int motion_format_json(char *buf, size_t size, const struct motion_sample *sample);
extern const char motion_csv_header[];
