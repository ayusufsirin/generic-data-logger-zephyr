#include "storage_sink.h"

#include "format_utils.h"
#include "measurement_record.h"
#include <limits.h>
#include "sample_dispatcher.h"
#include "storage_fs.h"

#include <errno.h>
#include <stdbool.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#include <zephyr/fs/fs.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(power_logger_storage_sink, LOG_LEVEL_INF);

#if IS_ENABLED(CONFIG_POWER_LOGGER_SD_CSV)

#define STORAGE_THREAD_STACK_SIZE 4096
#define STORAGE_THREAD_PRIORITY   4

K_MSGQ_DEFINE(storage_sink_queue, sizeof(struct measurement_record),
	      CONFIG_POWER_LOGGER_SD_QUEUE_DEPTH, 4);
K_THREAD_STACK_DEFINE(storage_sink_thread_stack, STORAGE_THREAD_STACK_SIZE);
static struct k_thread storage_sink_thread_data;
struct log_stream {
    struct fs_file_t file;
    bool open;
    uint32_t written;
};
static struct log_stream power_log;
#if defined(CONFIG_GDL_MOTION_SOURCE)
static struct log_stream motion_log;
#endif
K_MUTEX_DEFINE(storage_io_lock);
static bool storage_sink_started;
static bool storage_sink_ready;
static atomic_t storage_sink_drop_count;
static uint32_t storage_sink_sample_count;
static uint32_t storage_sink_write_errors;
static int storage_sink_last_error;

static int storage_write_all(struct log_stream *stream, const char *data, size_t len)
{
    ssize_t written = storage_fs_write(&stream->file, data, len);
    if (written < 0) return (int)written;
    return (size_t)written == len ? 0 : -EIO;
}

static void close_stream(struct log_stream *stream)
{
    if (stream->open) (void)storage_fs_close(&stream->file);
    stream->open = false;
}
static void storage_sink_close_file(void)
{
    close_stream(&power_log);
#if defined(CONFIG_GDL_MOTION_SOURCE)
    close_stream(&motion_log);
#endif
    storage_sink_ready = false;
}

/* Never append to an existing file: even a damaged index cannot mix sessions. */
static int open_stream(struct log_stream *stream, bool motion)
{
    static const char header[] =
        "time_ms,voltage_v,current_a,power_w,mah,wh,raw_current_mv,raw_voltage_mv\n";
    const char *index_path = motion ? "/SD:/motion_index.txt" : "/SD:/log_index.txt";
    const char *pattern = motion ? "/SD:/motion_%04d.csv" : "/SD:/log_%04d.csv";
    char path[128];
    struct fs_file_t idx_file;
    struct fs_dirent stat;
    int index = 1;
    int ret = storage_fs_open(&idx_file, index_path, FS_O_READ);
    if (ret == 0) {
        char buf[16] = {0};
        ssize_t n = storage_fs_read(&idx_file, buf, sizeof(buf) - 1);
        (void)storage_fs_close(&idx_file);
        if (n > 0) {
            long previous = strtol(buf, NULL, 10);
            if (previous > 0 && previous < INT_MAX - 1) index = (int)previous + 1;
        }
    }
    for (;;) {
        snprintk(path, sizeof(path), pattern, index);
        ret = storage_fs_stat(path, &stat);
        if (ret == -ENOENT) break;
        if (ret < 0) return ret;
        if (index == INT_MAX) return -ENOSPC;
        index++;
    }
    ret = storage_fs_open(&stream->file, path, FS_O_CREATE | FS_O_WRITE);
    if (ret < 0) return ret;
    stream->open = true;
    stream->written = 0;
    const char *schema = header;
#if defined(CONFIG_GDL_MOTION_SOURCE)
    if (motion) schema = motion_csv_header;
#endif
    ret = storage_write_all(stream, schema, strlen(schema));
    if (ret == 0) ret = storage_fs_sync(&stream->file);
    if (ret < 0) { close_stream(stream); return ret; }
    /* Index is a hint; directory collision checks remain authoritative. */
    if (storage_fs_open(&idx_file, index_path, FS_O_CREATE | FS_O_WRITE) == 0) {
        char buf[16];
        int len = snprintk(buf, sizeof(buf), "%d", index);
        (void)storage_fs_write(&idx_file, buf, len);
        (void)storage_fs_close(&idx_file);
    }
    LOG_INF("CSV sink opened: %s", path);
    return 0;
}
static int storage_sink_open_log_file(void)
{
    int ret = storage_fs_ensure_ready();
    if (ret < 0) return ret;
#if defined(CONFIG_GDL_POWER_SOURCE)
    ret = open_stream(&power_log, false);
    if (ret < 0) goto fail;
#endif
#if defined(CONFIG_GDL_MOTION_SOURCE)
    ret = open_stream(&motion_log, true);
    if (ret < 0) goto fail;
#endif
    storage_sink_ready = true;
    storage_sink_last_error = 0;
    return 0;
fail:
    storage_sink_close_file();
    storage_fs_note_error(ret);
    return ret;
}

static int storage_sink_write_sample(const struct power_sample *sample)
{
	char voltage_v[24];
	char current_a[24];
	char power_w[24];
	char mah[24];
	char wh[24];
	char line[192];
	int len;
	int ret;

	format_float_3(voltage_v, sizeof(voltage_v), sample->voltage_v);
	format_float_3(current_a, sizeof(current_a), sample->current_a);
	format_float_3(power_w, sizeof(power_w), sample->power_w);
	format_float_3(mah, sizeof(mah), sample->mah);
	format_float_3(wh, sizeof(wh), sample->wh);

	len = snprintk(line, sizeof(line), "%llu,%s,%s,%s,%s,%s,%ld,%ld\n",
		       sample->time_ms, voltage_v, current_a, power_w, mah, wh,
		       (long)sample->raw_current_mv, (long)sample->raw_voltage_mv);
	if ((len <= 0) || ((size_t)len >= sizeof(line))) {
		return -ENOMEM;
	}

	ret = storage_write_all(&power_log, line, (size_t)len);
	if (ret < 0) {
		return ret;
	}

    return 0;
}

static int write_record(const struct measurement_record *record)
{
    struct log_stream *stream = &power_log;
    int ret;
#if defined(CONFIG_GDL_MOTION_SOURCE)
    if (record->kind == MEASUREMENT_MOTION) {
        char line[MOTION_CSV_MAX];
        stream = &motion_log;
        int len = motion_format_csv(line, sizeof(line), &record->data.motion);
        ret = len < 0 ? len : storage_write_all(stream, line, (size_t)len);
    } else
#endif
    {
        ret = storage_sink_write_sample(&record->data.power);
    }
    if (ret < 0) return ret;
    stream->written++;
    storage_sink_sample_count++;
    if (stream->written % CONFIG_POWER_LOGGER_CSV_SYNC_EVERY_N_SAMPLES == 0U) {
        ret = storage_fs_sync(&stream->file);
        if (ret < 0) return ret;
    }
#if CONFIG_POWER_LOGGER_SD_PROGRESS_EVERY_N_SAMPLES > 0
    if (storage_sink_sample_count % CONFIG_POWER_LOGGER_SD_PROGRESS_EVERY_N_SAMPLES == 0U) {
        LOG_INF("SD samples written: %lu drops=%ld errors=%lu", (unsigned long)storage_sink_sample_count,
                (long)atomic_get(&storage_sink_drop_count), (unsigned long)storage_sink_write_errors);
    }
#endif
    return 0;
}

static void storage_sink_thread_entry(void *arg1, void *arg2, void *arg3)
{
	struct measurement_record sample;

	ARG_UNUSED(arg1);
	ARG_UNUSED(arg2);
	ARG_UNUSED(arg3);

	while (true) {
		int ret;

		if (atomic_get(&power_logger_sinks_suspended)) {
			k_msgq_purge(&storage_sink_queue);
			k_sleep(K_MSEC(100));
			continue;
		}

		if (!storage_sink_ready) {
			k_mutex_lock(&storage_io_lock, K_FOREVER);
			ret = storage_sink_open_log_file();
			k_mutex_unlock(&storage_io_lock);
			if (ret < 0) {
				storage_sink_last_error = ret;
				LOG_WRN("SD mount/open failed: %d", ret);
				k_sleep(K_MSEC(CONFIG_POWER_LOGGER_SD_RETRY_DELAY_MS));
				continue;
			}
		}

		(void)k_msgq_get(&storage_sink_queue, &sample, K_FOREVER);

		if (atomic_get(&power_logger_sinks_suspended)) continue;
        k_mutex_lock(&storage_io_lock, K_FOREVER);
        ret = storage_sink_ready ? write_record(&sample) : -EIO;
		if (ret < 0) {
			storage_sink_last_error = ret;
            storage_sink_write_errors++;
			LOG_ERR("SD write failed: %d", ret);
			storage_sink_close_file();
			storage_fs_note_error(ret);
        }
        k_mutex_unlock(&storage_io_lock);
        if (ret < 0) k_sleep(K_MSEC(CONFIG_POWER_LOGGER_SD_RETRY_DELAY_MS));
	}
}

int storage_sink_init(void)
{
	int ret;

	ret = storage_fs_init();
	if (ret < 0) {
		return ret;
	}

	if (!storage_sink_started) {
		k_thread_create(&storage_sink_thread_data, storage_sink_thread_stack,
				K_THREAD_STACK_SIZEOF(storage_sink_thread_stack),
				storage_sink_thread_entry, NULL, NULL, NULL,
				STORAGE_THREAD_PRIORITY, 0, K_NO_WAIT);
		storage_sink_started = true;
	}

	return 0;
}

static int enqueue_record(const struct measurement_record *record)
{
    if (atomic_get(&power_logger_sinks_suspended)) return -EBUSY;
    int ret = k_msgq_put(&storage_sink_queue, record, K_NO_WAIT);
    if (ret < 0) atomic_inc(&storage_sink_drop_count);
    return ret;
}
int storage_sink_write(const struct power_sample *sample)
{
    if (!sample) return -EINVAL;
    struct measurement_record record = { .kind = MEASUREMENT_POWER, .data.power = *sample };
    return enqueue_record(&record);
}
#if defined(CONFIG_GDL_MOTION_SOURCE)
int storage_sink_write_motion(const struct motion_sample *sample)
{
    if (!sample) return -EINVAL;
    struct measurement_record record = { .kind = MEASUREMENT_MOTION, .data.motion = *sample };
    return enqueue_record(&record);
}
#endif
int storage_sink_flush(void)
{
    int ret = 0;
    k_mutex_lock(&storage_io_lock, K_FOREVER);
    if (power_log.open) ret = storage_fs_sync(&power_log.file);
#if defined(CONFIG_GDL_MOTION_SOURCE)
    if (motion_log.open) {
        int motion_ret = storage_fs_sync(&motion_log.file);
        if (!ret) ret = motion_ret;
    }
#endif
    if (ret < 0) {
        storage_sink_last_error = ret;
        storage_sink_close_file();
        storage_fs_note_error(ret);
    }
    k_mutex_unlock(&storage_io_lock);
    return ret;
}

int storage_sink_get_status(struct storage_sink_status *status)
{
	struct storage_fs_status fs_status;
	int ret;

	if (status == NULL) {
		return -EINVAL;
	}

	ret = storage_fs_get_status(&fs_status);
	if (ret < 0) {
		memset(&fs_status, 0, sizeof(fs_status));
	}

	status->ready = storage_sink_ready;
	status->mounted = fs_status.mounted;
	status->file_open = storage_sink_ready;
	status->samples_written = storage_sink_sample_count;
	status->queue_drops = (uint32_t)atomic_get(&storage_sink_drop_count);
	status->last_error = storage_sink_last_error;
	return 0;
}

#else

int storage_sink_init(void)
{
	return -ENOTSUP;
}

int storage_sink_write(const struct power_sample *sample)
{
	ARG_UNUSED(sample);
	return -ENOTSUP;
}

int storage_sink_flush(void)
{
	return -ENOTSUP;
}

int storage_sink_get_status(struct storage_sink_status *status)
{
	ARG_UNUSED(status);
	return -ENOTSUP;
}

#endif
