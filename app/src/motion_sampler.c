#include "motion_sampler.h"
#include "health_monitor.h"
#include "motion_sample.h"
#include "sample_dispatcher.h"
#include <errno.h>
#include <limits.h>
#include <zephyr/device.h>
#include <zephyr/drivers/sensor.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/util.h>
LOG_MODULE_REGISTER(gdl_motion, LOG_LEVEL_INF);

/* Selected overlays and build-time source flags must agree. */
BUILD_ASSERT(DT_NODE_HAS_STATUS(DT_NODELABEL(gdl_mpu6050), okay) ==
             IS_ENABLED(CONFIG_GDL_SENSOR_MPU6050), "MPU6050 overlay/source mismatch");
BUILD_ASSERT(DT_NODE_HAS_STATUS(DT_NODELABEL(gdl_lsm_accel), okay) ==
             IS_ENABLED(CONFIG_GDL_SENSOR_LSM303DLHC), "LSM303DLHC accel overlay/source mismatch");
BUILD_ASSERT(DT_NODE_HAS_STATUS(DT_NODELABEL(gdl_lsm_mag), okay) ==
             IS_ENABLED(CONFIG_GDL_SENSOR_LSM303DLHC), "LSM303DLHC mag overlay/source mismatch");
BUILD_ASSERT(DT_NODE_HAS_STATUS(DT_NODELABEL(gdl_adxl345), okay) ==
             IS_ENABLED(CONFIG_GDL_SENSOR_ADXL345), "ADXL345 overlay/source mismatch");

#if defined(CONFIG_GDL_SENSOR_MPU6050)
#define MPU_NODE DT_NODELABEL(gdl_mpu6050)
BUILD_ASSERT(DT_NODE_HAS_STATUS(MPU_NODE, okay), "MPU6050 requires its devicetree overlay");
BUILD_ASSERT(IS_ENABLED(CONFIG_MPU6050) && DT_NODE_HAS_COMPAT(MPU_NODE, invensense_mpu6050),
             "MPU6050 requires CONFIG_MPU6050 and its native driver compatible");
static const struct device *const mpu = DEVICE_DT_GET(MPU_NODE);
#endif

#if defined(CONFIG_GDL_SENSOR_LSM303DLHC)
#define LSM_ACCEL_NODE DT_NODELABEL(gdl_lsm_accel)
#define LSM_MAG_NODE DT_NODELABEL(gdl_lsm_mag)
BUILD_ASSERT(DT_NODE_HAS_STATUS(LSM_ACCEL_NODE, okay) && DT_NODE_HAS_STATUS(LSM_MAG_NODE, okay),
             "LSM303DLHC requires its devicetree overlay");
BUILD_ASSERT(IS_ENABLED(CONFIG_LIS2DH) && DT_NODE_HAS_COMPAT(LSM_ACCEL_NODE, st_lis2dh),
             "LSM303DLHC accel requires CONFIG_LIS2DH and st,lis2dh compatible");
BUILD_ASSERT(IS_ENABLED(CONFIG_LSM303DLHC_MAGN) &&
             DT_NODE_HAS_COMPAT(LSM_MAG_NODE, st_lsm303dlhc_magn),
             "LSM303DLHC mag requires CONFIG_LSM303DLHC_MAGN and its native driver compatible");
static const struct device *const lsm_accel = DEVICE_DT_GET(LSM_ACCEL_NODE);
static const struct device *const lsm_mag = DEVICE_DT_GET(LSM_MAG_NODE);
#endif

#if defined(CONFIG_GDL_SENSOR_ADXL345)
#define ADXL_NODE DT_NODELABEL(gdl_adxl345)
BUILD_ASSERT(DT_NODE_HAS_STATUS(ADXL_NODE, okay), "ADXL345 requires its devicetree overlay");
BUILD_ASSERT(IS_ENABLED(CONFIG_ADXL345) && DT_NODE_HAS_COMPAT(ADXL_NODE, adi_adxl345),
             "ADXL345 requires CONFIG_ADXL345 and its native driver compatible");
static const struct device *const adxl = DEVICE_DT_GET(ADXL_NODE);
#endif

K_THREAD_STACK_DEFINE(motion_stack, 3072);
static struct k_thread motion_thread;
static uint32_t enabled, ready;
static uint32_t failures[MOTION_GROUP_COUNT];
static uint32_t missed;
#if defined(CONFIG_GDL_SENSOR_LSM303DLHC)
static uint32_t mag_retry_recovered;

/* Native v4.4.0 returns -EIO for both data-not-ready and bus errors.
 * Retry only a bounded number of times; never reuse cached data as valid.
 * Sleep time is bounded by attempt count, not a guarantee on I2C latency.
 */
static int fetch_lsm_mag(void)
{
    int ret = sensor_sample_fetch(lsm_mag);
    for (unsigned int retry = 0; ret == -EIO && retry < 3U; retry++) {
        k_msleep(1);
        ret = sensor_sample_fetch(lsm_mag);
        if (ret == 0) {
            mag_retry_recovered++;
        }
    }
    return ret;
}
#endif

#if defined(CONFIG_GDL_MOTION_BRINGUP_DIAG)
enum timing_slot { T_MPU, T_LSM_ACC, T_LSM_MAG, T_ADXL, T_DISPATCH,
                   T_CYCLE, T_INTERVAL, T_WAKE, T_COUNT };
static struct timing_stat {
    uint64_t sum;
    uint32_t max;
    uint32_t n;
} timing[T_COUNT];
static uint32_t diag_executed, diag_last_missed;
static int64_t diag_previous_tick;

static void timing_add(enum timing_slot slot, uint32_t us)
{
    struct timing_stat *v = &timing[slot];
    v->sum += us;
    v->max = MAX(v->max, us);
    v->n++;
}

static uint32_t timing_avg(enum timing_slot slot)
{
    const struct timing_stat *v = &timing[slot];
    return v->n ? (uint32_t)(v->sum / v->n) : 0U;
}

static void timing_finish(enum timing_slot slot, uint32_t start)
{
    timing_add(slot, k_cyc_to_us_floor32(k_cycle_get_32() - start));
}

#define DIAG_BEGIN(name) uint32_t name = k_cycle_get_32()
#define DIAG_END(slot, name) timing_finish(slot, name)

static void timing_report(void)
{
    if (++diag_executed % 100U != 0U) {
        return;
    }
    LOG_INF("DIAG n=100 executed_total=%u missed_delta=%u",
            diag_executed, missed - diag_last_missed);
    LOG_INF("DIAG reads mpu=%u lsm_acc=%u lsm_mag=%u adxl=%u",
            timing[T_MPU].n, timing[T_LSM_ACC].n, timing[T_LSM_MAG].n, timing[T_ADXL].n);
    LOG_INF("DIAG avg_us mpu=%u lsm_acc=%u lsm_mag=%u adxl=%u",
            timing_avg(T_MPU), timing_avg(T_LSM_ACC), timing_avg(T_LSM_MAG), timing_avg(T_ADXL));
    LOG_INF("DIAG max_us mpu=%u lsm_acc=%u lsm_mag=%u adxl=%u",
            timing[T_MPU].max, timing[T_LSM_ACC].max, timing[T_LSM_MAG].max, timing[T_ADXL].max);
    LOG_INF("DIAG dispatch_us avg=%u max=%u", timing_avg(T_DISPATCH), timing[T_DISPATCH].max);
    LOG_INF("DIAG cycle_us avg=%u max=%u", timing_avg(T_CYCLE), timing[T_CYCLE].max);
    LOG_INF("DIAG interval_us n=%u avg=%u max=%u", timing[T_INTERVAL].n,
            timing_avg(T_INTERVAL), timing[T_INTERVAL].max);
    LOG_INF("DIAG wake_late_us avg=%u max=%u", timing_avg(T_WAKE), timing[T_WAKE].max);
    diag_last_missed = missed;
    for (size_t i = 0; i < T_COUNT; i++) {
        timing[i] = (struct timing_stat){0};
    }
}
#else
#define DIAG_BEGIN(name) do { } while (0)
#define DIAG_END(slot, name) do { } while (0)
#endif

static bool configure_device(const struct device *dev, uint32_t mask)
{
    enabled |= mask;
    if (!device_is_ready(dev)) {
        LOG_ERR("Motion device not ready: %s", dev->name);
        return false;
    }
    ready |= mask;
    LOG_INF("Motion device ready: %s", dev->name);
    return true;
}

int motion_sampler_init(void)
{
#if defined(CONFIG_GDL_SENSOR_MPU6050)
    configure_device(mpu, MOTION_BIT(MOTION_MPU_ACCEL) | MOTION_BIT(MOTION_MPU_GYRO));
#endif
#if defined(CONFIG_GDL_SENSOR_LSM303DLHC)
    /* The GY-511 accel failed early boot init but succeeds at app startup. */
    if (!device_is_ready(lsm_accel)) {
        int ret = device_init(lsm_accel);
        LOG_INF("LSM303 accel init: ret=%d ready=%d", ret, device_is_ready(lsm_accel));
    }
    configure_device(lsm_accel, MOTION_BIT(MOTION_LSM_ACCEL));
    configure_device(lsm_mag, MOTION_BIT(MOTION_LSM_MAG));
#endif
#if defined(CONFIG_GDL_SENSOR_ADXL345)
    /* Zephyr 4.4.0 polling init writes 25 Hz even with odr=100 Hz in DT.
     * Set it via the native API, which also updates driver state.
     */
    if (configure_device(adxl, MOTION_BIT(MOTION_ADXL_ACCEL))) {
        const struct sensor_value odr = { .val1 = 100, .val2 = 0 };
        int ret = sensor_attr_set(adxl, SENSOR_CHAN_ACCEL_XYZ,
                                  SENSOR_ATTR_SAMPLING_FREQUENCY, &odr);
        if (ret < 0) {
            ready &= ~MOTION_BIT(MOTION_ADXL_ACCEL);
            LOG_ERR("ADXL345 ODR setup failed: %d", ret);
        } else {
            LOG_INF("ADXL345 ODR configured: 100 Hz");
        }
    }
#endif
    return ready ? 0 : -ENODEV;
}

static void read_vector(const struct device *dev, enum sensor_channel channel,
                        enum motion_group_id id, int fetch_result, bool magnetic,
                        struct motion_sample *s)
{
    struct sensor_value values[3];
    uint32_t bit = MOTION_BIT(id);
    if (!(ready & bit)) {
        failures[id]++;
        return;
    }
    if (fetch_result < 0 || sensor_channel_get(dev, channel, values) < 0) {
        failures[id]++;
        return;
    }
    for (size_t i = 0; i < 3; i++) {
        int64_t micro = (int64_t)values[i].val1 * 1000000 + values[i].val2;
        /* Zephyr magnetic channel: gauss; 1 G = 100 uT. */
        int64_t scaled = micro / (magnetic ? 10 : 1000);
        if (scaled < INT32_MIN || scaled > INT32_MAX) {
            failures[id]++;
            return;
        }
        s->groups[id].xyz[i] = (int32_t)scaled;
    }
    s->groups[id].time_ms = (uint64_t)k_uptime_get();
    s->valid |= bit;
}

static void motion_collect(struct motion_sample *s)
{
#if defined(CONFIG_GDL_SENSOR_MPU6050)
    DIAG_BEGIN(mpu_start);
    int ret = (ready & MOTION_BIT(MOTION_MPU_ACCEL)) ? sensor_sample_fetch(mpu) : -ENODEV;
    read_vector(mpu, SENSOR_CHAN_ACCEL_XYZ, MOTION_MPU_ACCEL, ret, false, s);
    read_vector(mpu, SENSOR_CHAN_GYRO_XYZ, MOTION_MPU_GYRO, ret, false, s);
    if (ready & MOTION_BIT(MOTION_MPU_ACCEL)) {
        DIAG_END(T_MPU, mpu_start);
    }
#endif
#if defined(CONFIG_GDL_SENSOR_LSM303DLHC)
    DIAG_BEGIN(acc_start);
    int accel_ret = (ready & MOTION_BIT(MOTION_LSM_ACCEL)) ? sensor_sample_fetch(lsm_accel) : -ENODEV;
    read_vector(lsm_accel, SENSOR_CHAN_ACCEL_XYZ, MOTION_LSM_ACCEL, accel_ret, false, s);
    if (ready & MOTION_BIT(MOTION_LSM_ACCEL)) {
        DIAG_END(T_LSM_ACC, acc_start);
    }
    DIAG_BEGIN(mag_start);
    int mag_ret = (ready & MOTION_BIT(MOTION_LSM_MAG)) ? fetch_lsm_mag() : -ENODEV;
    read_vector(lsm_mag, SENSOR_CHAN_MAGN_XYZ, MOTION_LSM_MAG, mag_ret, true, s);
    if (ready & MOTION_BIT(MOTION_LSM_MAG)) {
        DIAG_END(T_LSM_MAG, mag_start);
    }
#endif
#if defined(CONFIG_GDL_SENSOR_ADXL345)
    DIAG_BEGIN(adxl_start);
    int adxl_ret = (ready & MOTION_BIT(MOTION_ADXL_ACCEL)) ? sensor_sample_fetch(adxl) : -ENODEV;
    read_vector(adxl, SENSOR_CHAN_ACCEL_XYZ, MOTION_ADXL_ACCEL, adxl_ret, false, s);
    if (ready & MOTION_BIT(MOTION_ADXL_ACCEL)) {
        DIAG_END(T_ADXL, adxl_start);
    }
#endif
}

static void motion_entry(void *a, void *b, void *c)
{
    ARG_UNUSED(a); ARG_UNUSED(b); ARG_UNUSED(c);
    int64_t next = k_uptime_get();
    int watchdog_channel = health_monitor_watch(2000, "motion");
    uint32_t sequence = 0;
    for (;;) {
        DIAG_BEGIN(cycle_start);
#if defined(CONFIG_GDL_MOTION_BRINGUP_DIAG)
        int64_t tick = k_uptime_ticks();
        if (diag_executed != 0U) {
            timing_add(T_INTERVAL, (uint32_t)k_ticks_to_us_floor64(tick - diag_previous_tick));
        }
        diag_previous_tick = tick;
        int64_t late_ms = k_uptime_get() - next;
        timing_add(T_WAKE, late_ms > 0 ? (uint32_t)(late_ms * 1000) : 0U);
#endif
        struct motion_sample s = { .time_ms = (uint64_t)k_uptime_get(),
                                   .sequence = sequence++, .enabled = enabled };
        motion_collect(&s);
        DIAG_BEGIN(dispatch_start);
        (void)sample_dispatcher_dispatch_motion(&s);
        DIAG_END(T_DISPATCH, dispatch_start);
        DIAG_END(T_CYCLE, cycle_start);
        if (s.sequence % 250U == 0U) {
            LOG_INF("Motion seq=%u enabled=0x%x valid=0x%x missed=%u errors=%u/%u/%u/%u/%u",
                    s.sequence, enabled, s.valid, missed, failures[0], failures[1],
                    failures[2], failures[3], failures[4]);
#if defined(CONFIG_GDL_SENSOR_LSM303DLHC)
            LOG_INF("LSM303 mag retry recovered=%u final_failures=%u",
                    mag_retry_recovered, failures[MOTION_LSM_MAG]);
#endif
        }
#if defined(CONFIG_GDL_MOTION_BRINGUP_DIAG)
        timing_report();
#endif
        health_monitor_feed(watchdog_channel);
        next += CONFIG_GDL_MOTION_PERIOD_MS;
        int64_t now = k_uptime_get();
        if (next <= now) {
            uint32_t skip = (uint32_t)((now - next) / CONFIG_GDL_MOTION_PERIOD_MS + 1);
            missed += skip;
            sequence += skip;
            next += (int64_t)skip * CONFIG_GDL_MOTION_PERIOD_MS;
        }
        k_msleep((int32_t)(next - now));
    }
}

void motion_sampler_start(void)
{
    k_thread_create(&motion_thread, motion_stack, K_THREAD_STACK_SIZEOF(motion_stack),
                    motion_entry, NULL, NULL, NULL, 3, 0, K_NO_WAIT);
}
