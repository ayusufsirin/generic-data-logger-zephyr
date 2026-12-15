#include "motion_sample.h"
#include <errno.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>

const char motion_csv_header[] =
    "time_ms,sequence,enabled_mask,valid_mask,"
    "mpu_accel_time_ms,mpu_ax_m_s2,mpu_ay_m_s2,mpu_az_m_s2,"
    "mpu_gyro_time_ms,mpu_gx_rad_s,mpu_gy_rad_s,mpu_gz_rad_s,"
    "lsm_accel_time_ms,lsm_ax_m_s2,lsm_ay_m_s2,lsm_az_m_s2,"
    "lsm_mag_time_ms,lsm_mx_ut,lsm_my_ut,lsm_mz_ut,"
    "adxl_accel_time_ms,adxl_ax_m_s2,adxl_ay_m_s2,adxl_az_m_s2\n";

struct writer { char *buf; size_t size; size_t used; int error; };
static void append(struct writer *w, const char *fmt, ...)
{
    if (w->error) return;
    va_list args;
    va_start(args, fmt);
    int n = vsnprintf(w->buf + w->used, w->size - w->used, fmt, args);
    va_end(args);
    if (n < 0 || (size_t)n >= w->size - w->used) {
        w->error = -ENOSPC;
        return;
    }
    w->used += (size_t)n;
}
static void number(struct writer *w, int32_t value)
{
    int64_t wide = value;
    uint32_t mag = (uint32_t)(wide < 0 ? -wide : wide);
    append(w, "%s%" PRIu32 ".%03" PRIu32, value < 0 ? "-" : "", mag / 1000, mag % 1000);
}
int motion_format_csv(char *buf, size_t size, const struct motion_sample *s)
{
    if (!buf || !size || !s) return -EINVAL;
    struct writer w = {buf, size, 0, 0};
    append(&w, "%" PRIu64 ",%" PRIu32 ",%" PRIu32 ",%" PRIu32,
           s->time_ms, s->sequence, s->enabled, s->valid & s->enabled);
    for (unsigned i = 0; i < MOTION_GROUP_COUNT; i++) {
        if (!(s->enabled & s->valid & MOTION_BIT(i))) {
            append(&w, ",,,,");
            continue;
        }
        append(&w, ",%" PRIu64, s->groups[i].time_ms);
        for (unsigned j = 0; j < 3; j++) {
            append(&w, ","); number(&w, s->groups[i].xyz[j]);
        }
    }
    append(&w, "\n");
    return w.error ? w.error : (int)w.used;
}

int motion_format_json(char *buf, size_t size, const struct motion_sample *s)
{
    static const char *const names[] = { "mpu6050_accel", "mpu6050_gyro",
        "lsm303dlhc_accel", "lsm303dlhc_mag", "adxl345_accel" };
    static const char *const units[] = { "m/s2", "rad/s", "m/s2", "uT", "m/s2" };
    if (!buf || !size || !s) return -EINVAL;
    struct writer w = {buf, size, 0, 0};
    append(&w, "{\"time_ms\":%" PRIu64 ",\"sequence\":%" PRIu32 ",\"enabled_mask\":%" PRIu32
           ",\"valid_mask\":%" PRIu32, s->time_ms, s->sequence, s->enabled, s->valid & s->enabled);
    for (unsigned i = 0; i < MOTION_GROUP_COUNT; i++) {
        if (!(s->enabled & MOTION_BIT(i))) continue;
        append(&w, ",\"%s\":{\"unit\":\"%s\",", names[i], units[i]);
        if (!(s->valid & MOTION_BIT(i))) {
            append(&w, "\"valid\":false,\"time_ms\":null,\"xyz\":null}");
            continue;
        }
        append(&w, "\"valid\":true,\"time_ms\":%" PRIu64 ",\"xyz\":[", s->groups[i].time_ms);
        for (unsigned j = 0; j < 3; j++) {
            if (j) append(&w, ",");
            number(&w, s->groups[i].xyz[j]);
        }
        append(&w, "]}");
    }
    append(&w, "}");
    return w.error ? w.error : (int)w.used;
}
