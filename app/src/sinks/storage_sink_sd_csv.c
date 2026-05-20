#include "storage_sink.h"

#include "format_utils.h"

#include <errno.h>
#include <stdio.h>
#include <stdbool.h>
#include <string.h>
#include <zephyr/fs/fs.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/printk.h>

LOG_MODULE_REGISTER(power_logger_storage_sink, LOG_LEVEL_INF);

static struct fs_file_t log_file;
static uint32_t samples_since_sync;
static bool file_open;

static int write_str(const char *s)
{
    ssize_t written = fs_write(&log_file, s, strlen(s));
    if (written < 0) {
        return (int)written;
    }
    if ((size_t)written != strlen(s)) {
        return -EIO;
    }
    return 0;
}

int storage_sink_init(void)
{
    fs_file_t_init(&log_file);

    int ret = fs_open(&log_file, CONFIG_POWER_LOGGER_CSV_PATH,
                      FS_O_CREATE | FS_O_WRITE | FS_O_APPEND);
    if (ret < 0) {
        LOG_ERR("failed to open %s: %d", CONFIG_POWER_LOGGER_CSV_PATH, ret);
        return ret;
    }

    file_open = true;
    samples_since_sync = 0;

    ret = write_str("time_ms,voltage_v,current_a,power_w,mah,wh,raw_current_mv,raw_voltage_mv\n");
    if (ret < 0) {
        return ret;
    }

    LOG_INF("CSV sink opened: %s", CONFIG_POWER_LOGGER_CSV_PATH);
    return 0;
}

int storage_sink_write(const struct power_sample *sample)
{
    if (sample == NULL) {
        return -EINVAL;
    }
    if (!file_open) {
        return -ENODEV;
    }

    char v[24];
    char i[24];
    char p[24];
    char mah[24];
    char wh[24];
    char line[192];

    format_float_3(v, sizeof(v), sample->voltage_v);
    format_float_3(i, sizeof(i), sample->current_a);
    format_float_3(p, sizeof(p), sample->power_w);
    format_float_3(mah, sizeof(mah), sample->mah);
    format_float_3(wh, sizeof(wh), sample->wh);

    int len = snprintk(line, sizeof(line), "%llu,%s,%s,%s,%s,%s,%ld,%ld\n",
                       sample->time_ms, v, i, p, mah, wh,
                       (long)sample->raw_current_mv, (long)sample->raw_voltage_mv);
    if ((len < 0) || ((size_t)len >= sizeof(line))) {
        return -ENOMEM;
    }

    int ret = write_str(line);
    if (ret < 0) {
        return ret;
    }

    samples_since_sync++;
    if (samples_since_sync >= CONFIG_POWER_LOGGER_CSV_SYNC_EVERY_N_SAMPLES) {
        samples_since_sync = 0;
        return fs_sync(&log_file);
    }

    return 0;
}

int storage_sink_flush(void)
{
    if (!file_open) {
        return 0;
    }
    return fs_sync(&log_file);
}
