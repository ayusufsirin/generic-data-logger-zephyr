#include "motion_sample.h"
#include <assert.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>

int main(void)
{
    char csv[MOTION_CSV_MAX], json[MOTION_JSON_MAX];
    struct motion_sample s = { .time_ms = 1234567890123ULL, .sequence = 17,
        .enabled = MOTION_BIT(MOTION_MPU_ACCEL) | MOTION_BIT(MOTION_LSM_MAG),
        .valid = MOTION_BIT(MOTION_MPU_ACCEL) | MOTION_BIT(MOTION_ADXL_ACCEL) };
    s.groups[MOTION_MPU_ACCEL].time_ms = s.time_ms + 1;
    s.groups[MOTION_MPU_ACCEL].xyz[0] = -1;
    s.groups[MOTION_MPU_ACCEL].xyz[1] = 0;
    s.groups[MOTION_MPU_ACCEL].xyz[2] = 9810;
    int n = motion_format_csv(csv, sizeof(csv), &s);
    assert(n > 0 && n == (int)strlen(csv));
    int m = motion_format_json(json, sizeof(json), &s);
    assert(m > 0 && m == (int)strlen(json));
    assert(strstr(json, "\"valid_mask\":1") && strstr(json, "-0.001"));
    assert(strstr(json, "\"xyz\":null") && !strstr(json, "adxl345"));
    printf("%s%s%s\n", motion_csv_header, csv, json);
    /* All groups, signed extremes and largest counters/timestamps. */
    s.enabled = s.valid = (1U << MOTION_GROUP_COUNT) - 1;
    s.sequence = UINT32_MAX;
    s.time_ms = UINT64_MAX;
    for (unsigned i = 0; i < MOTION_GROUP_COUNT; i++) {
        s.groups[i].time_ms = UINT64_MAX;
        s.groups[i].xyz[0] = INT32_MIN;
        s.groups[i].xyz[1] = INT32_MAX;
        s.groups[i].xyz[2] = -1;
    }
    assert(motion_format_csv(csv, sizeof(csv), &s) > 0);
    assert(motion_format_json(json, sizeof(json), &s) > 0);
    assert(motion_format_csv(csv, 10, &s) == -ENOSPC);
    assert(motion_format_json(json, 10, &s) == -ENOSPC);
    assert(motion_format_json(NULL, 10, &s) == -EINVAL);
    assert(motion_format_csv(csv, 0, &s) == -EINVAL);
    return 0;
}
