#include "storage_sink.h"

#include "format_utils.h"
#include "measurement_record.h"
#include <limits.h>
#include "sample_dispatcher.h"
#include "storage_fs.h"
#include "storage_policy.h"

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
#define STORAGE_THREAD_PRIORITY   5

K_MSGQ_DEFINE(storage_sink_queue, sizeof(struct measurement_record),
	      CONFIG_POWER_LOGGER_SD_QUEUE_DEPTH, 4);
K_THREAD_STACK_DEFINE(storage_sink_thread_stack, STORAGE_THREAD_STACK_SIZE);
static struct k_thread storage_sink_thread_data;
struct log_stream {
    struct fs_file_t file;
    bool open;
    uint32_t pending;
    int64_t last_sync_ms;
    char name[32];
};
static struct log_stream power_log;
#if defined(CONFIG_GDL_MOTION_SOURCE)
static struct log_stream motion_log;
#endif
K_MUTEX_DEFINE(storage_io_lock);
static struct k_spinlock status_meta_lock;
static char status_power_file[32];
static char status_motion_file[32];
static uint64_t status_free_bytes;
static uint64_t status_total_bytes;
static bool storage_sink_started;
static atomic_t storage_sink_ready;
K_SEM_DEFINE(storage_first_attempt, 0, 1);
static atomic_t storage_sink_not_recording;
static atomic_t storage_sink_synced;
static atomic_t storage_sink_high_water;
static atomic_t storage_sink_close_errors;
static atomic_t storage_sink_failed_records;
static atomic_t storage_sink_uncommitted;
static atomic_t storage_sink_state;
static atomic_t storage_sink_inflight;
static atomic_t storage_sink_pause_result;
static atomic_t storage_sink_rotate_result;
static atomic_t storage_sink_start_result;
static atomic_t storage_start_waiter;
K_SEM_DEFINE(storage_pause_ack, 0, 1);
K_SEM_DEFINE(storage_rotate_ack, 0, 1);
K_SEM_DEFINE(storage_start_ack, 0, 1);
K_MUTEX_DEFINE(storage_control_lock);
static atomic_t storage_sink_drop_count;
static atomic_t storage_sink_sample_count;
static atomic_t storage_sink_write_errors;
static atomic_t storage_sink_last_error;

static void update_stream_meta(bool motion, const char *name)
{
    k_spinlock_key_t key = k_spin_lock(&status_meta_lock);
    char *dst = motion ? status_motion_file : status_power_file;
    if (name && name[0]) {
        snprintk(dst, sizeof(status_motion_file), "%s", name);
    } else {
        dst[0] = '\0';
    }
    k_spin_unlock(&status_meta_lock, key);
}

static void refresh_sd_space(void)
{
    uint64_t free_b = 0, total_b = 0;
    if (storage_fs_statvfs(&free_b, &total_b) == 0) {
        k_spinlock_key_t key = k_spin_lock(&status_meta_lock);
        status_free_bytes = free_b;
        status_total_bytes = total_b;
        k_spin_unlock(&status_meta_lock, key);
    }
}

static int storage_write_all(struct log_stream *stream, const char *data, size_t len)
{
    off_t start = storage_fs_tell(&stream->file);
    if (start < 0) return (int)start;
    ssize_t written = storage_fs_write(&stream->file, data, len);
    if (written >= 0 && (size_t)written == len) return 0;
    /* Best effort rollback to the last complete row; no claim of repair if
     * the media itself fails. Never append another row to this file. */
    int trim = storage_fs_truncate(&stream->file, start);
    if (trim < 0) LOG_ERR("CSV partial row rollback failed: %d", trim);
    return written < 0 ? (int)written : -EIO;
}

static int sync_stream(struct log_stream *stream)
{
    if (!stream->open || !stream->pending) return 0;
    int ret = storage_fs_sync(&stream->file);
    if (!ret) {
        atomic_add(&storage_sink_synced, stream->pending);
        stream->pending = 0;
        stream->last_sync_ms = k_uptime_get();
    }
    return ret;
}
static int close_stream(struct log_stream *stream, bool motion)
{
    if (!stream->open) {
        stream->name[0] = '\0';
        update_stream_meta(motion, NULL);
        return 0;
    }
    int ret = sync_stream(stream);
    int close_ret = storage_fs_close(&stream->file);
    stream->open = false;
    stream->name[0] = '\0';
    update_stream_meta(motion, NULL);
    if (stream->pending) atomic_add(&storage_sink_uncommitted, stream->pending);
    stream->pending = 0;
    if (close_ret < 0) atomic_inc(&storage_sink_close_errors);
    return ret < 0 ? ret : close_ret;
}
static int storage_sink_close_file(void)
{
    atomic_clear(&storage_sink_ready);
    int ret = close_stream(&power_log, false);
#if defined(CONFIG_GDL_MOTION_SOURCE)
    int mret = close_stream(&motion_log, true);
    if (!ret) ret = mret;
#endif
    if (ret < 0) { atomic_set(&storage_sink_last_error, ret); storage_fs_note_error(ret); }
    return ret;
}

/* Directory contents are authoritative, not a mutable index file. Only this
 * writer can create log names; HTTP is read-only. Never reuse an existing path. */
static int open_stream(struct log_stream *stream, bool motion)
{
    static const char header[] =
        "time_ms,voltage_v,current_a,power_w,mah,wh,raw_current_mv,raw_voltage_mv\n";
    const char *pattern = motion ? "/SD:/motion_%04d.csv" : "/SD:/log_%04d.csv";
    const char *prefix = motion ? "motion_" : "log_";
    struct fs_dir_t dir;
    struct fs_dirent stat;
    char path[128];
    int index = 1;
    int ret = storage_fs_opendir(&dir, "/SD:");
    if (ret < 0) return ret;
    while (!(ret = storage_fs_readdir(&dir, &stat)) && stat.name[0]) {
        if (stat.type != FS_DIR_ENTRY_FILE || !gdl_log_name(stat.name) ||
            strncmp(stat.name, prefix, strlen(prefix))) continue;
        long previous = strtol(stat.name + strlen(prefix), NULL, 10);
        if (previous >= INT_MAX - 1) { ret = -ENOSPC; break; }
        if (previous >= index) index = (int)previous + 1;
    }
    int close_ret = storage_fs_closedir(&dir);
    if (ret < 0) return ret;
    if (close_ret < 0) return close_ret;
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
    stream->pending = 0;
    const char *schema = header;
#if defined(CONFIG_GDL_MOTION_SOURCE)
    if (motion) schema = motion_csv_header;
#endif
    ret = storage_write_all(stream, schema, strlen(schema));
    if (!ret) ret = storage_fs_sync(&stream->file);
    if (ret < 0) { (void)close_stream(stream, motion); return ret; }
    stream->last_sync_ms = k_uptime_get();
    const char *base = strrchr(path, '/');
    snprintk(stream->name, sizeof(stream->name), "%s", base ? base + 1 : path);
    update_stream_meta(motion, stream->name);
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
    refresh_sd_space();
    atomic_set(&storage_sink_ready, 1);
    atomic_clear(&storage_sink_last_error);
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
    if (ret < 0) { atomic_inc(&storage_sink_failed_records); return ret; }
    stream->pending++;
    atomic_inc(&storage_sink_sample_count);
    if (gdl_sync_due(stream->pending, CONFIG_POWER_LOGGER_CSV_SYNC_EVERY_N_SAMPLES,
                     k_uptime_get() - stream->last_sync_ms, CONFIG_POWER_LOGGER_CSV_SYNC_MAX_MS)) {
        ret = sync_stream(stream);
        if (ret < 0) return ret;
    }
#if CONFIG_POWER_LOGGER_SD_PROGRESS_EVERY_N_SAMPLES > 0
    if ((uint32_t)atomic_get(&storage_sink_sample_count) % CONFIG_POWER_LOGGER_SD_PROGRESS_EVERY_N_SAMPLES == 0U) {
        LOG_INF("SD samples written: %lu drops=%ld errors=%lu synced=%ld offline=%ld high_water=%ld",
                (unsigned long)atomic_get(&storage_sink_sample_count),
                (long)atomic_get(&storage_sink_drop_count),
                (unsigned long)atomic_get(&storage_sink_write_errors),
                (long)atomic_get(&storage_sink_synced), (long)atomic_get(&storage_sink_not_recording),
                (long)atomic_get(&storage_sink_high_water));
    }
#endif
    return 0;
}

static int sync_due_streams(void)
{
    int ret = 0;
    if (gdl_sync_due(power_log.pending, CONFIG_POWER_LOGGER_CSV_SYNC_EVERY_N_SAMPLES,
                     k_uptime_get() - power_log.last_sync_ms, CONFIG_POWER_LOGGER_CSV_SYNC_MAX_MS))
        ret = sync_stream(&power_log);
#if defined(CONFIG_GDL_MOTION_SOURCE)
    if (!ret && gdl_sync_due(motion_log.pending, CONFIG_POWER_LOGGER_CSV_SYNC_EVERY_N_SAMPLES,
                             k_uptime_get() - motion_log.last_sync_ms, CONFIG_POWER_LOGGER_CSV_SYNC_MAX_MS))
        ret = sync_stream(&motion_log);
#endif
    return ret;
}
static void storage_sink_thread_entry(void *arg1, void *arg2, void *arg3)
{
    struct measurement_record sample;
    ARG_UNUSED(arg1); ARG_UNUSED(arg2); ARG_UNUSED(arg3);
    bool first = true;
    for (;;) {
        int ret;
        atomic_val_t state = atomic_get(&storage_sink_state);
        if (state == STORAGE_RECORDING_STOPPED) { k_sleep(K_MSEC(50)); continue; }
        if (state == STORAGE_RECORDING_STOPPING && !atomic_get(&storage_sink_inflight)) {
            if (!atomic_get(&storage_sink_ready) || !k_msgq_num_used_get(&storage_sink_queue)) {
                k_mutex_lock(&storage_io_lock, K_FOREVER);
                bool pending = k_msgq_num_used_get(&storage_sink_queue) != 0;
                bool was_ready = atomic_get(&storage_sink_ready) != 0;
                int close_ret = storage_sink_close_file();
                int unmount_ret = storage_fs_quiesce();
                if (!close_ret) close_ret = unmount_ret;
                /* A failed/not-ready medium cannot acknowledge a durable drain. */
                if (pending || !was_ready || atomic_get(&storage_sink_last_error)) {
                    if (!close_ret) close_ret = -EIO;
                }
                atomic_set(&storage_sink_pause_result, close_ret);
                atomic_set(&storage_sink_state, STORAGE_RECORDING_STOPPED);
                k_mutex_unlock(&storage_io_lock);
                k_sem_give(&storage_pause_ack);
                if (first) { k_sem_give(&storage_first_attempt); first = false; }
                continue;
            }
        }
        if (state == STORAGE_RECORDING_ROTATING && !atomic_get(&storage_sink_inflight)) {
            if (!atomic_get(&storage_sink_ready) || !k_msgq_num_used_get(&storage_sink_queue)) {
                k_mutex_lock(&storage_io_lock, K_FOREVER);
                bool pending = k_msgq_num_used_get(&storage_sink_queue) != 0;
                bool was_ready = atomic_get(&storage_sink_ready) != 0;
                int close_ret = storage_sink_close_file();
                int open_ret = (!close_ret && !pending && was_ready)
                               ? storage_sink_open_log_file()
                               : (close_ret ? close_ret : -EIO);
                int rotate_ret = close_ret ? close_ret : open_ret;
                atomic_set(&storage_sink_rotate_result, rotate_ret);
                atomic_set(&storage_sink_state, STORAGE_RECORDING_RUNNING);
                k_mutex_unlock(&storage_io_lock);
                k_sem_give(&storage_rotate_ack);
                continue;
            }
        }
        if (!atomic_get(&storage_sink_ready)) {
            k_mutex_lock(&storage_io_lock, K_FOREVER);
            ret = storage_sink_open_log_file();
            k_mutex_unlock(&storage_io_lock);
            if (first) { k_sem_give(&storage_first_attempt); first = false; }
            if (atomic_cas(&storage_start_waiter, 1, 0)) {
                atomic_set(&storage_sink_start_result, ret);
                k_sem_give(&storage_start_ack);
            }
            if (ret < 0) {
                atomic_set(&storage_sink_last_error, ret);
                LOG_WRN("SD mount/open failed: %d", ret);
                k_sleep(K_MSEC(CONFIG_POWER_LOGGER_SD_RETRY_DELAY_MS));
                continue;
            }
        }
        ret = k_msgq_get(&storage_sink_queue, &sample, K_MSEC(100));
        k_mutex_lock(&storage_io_lock, K_FOREVER);
        if (!ret) ret = write_record(&sample);
        else ret = 0;
        if (!ret) ret = sync_due_streams();
        if (ret < 0) {
            atomic_inc(&storage_sink_write_errors);
            LOG_ERR("SD write/sync failed: %d", ret);
            storage_sink_close_file();
            atomic_set(&storage_sink_last_error, ret);
            storage_fs_note_error(ret);
        }
        k_mutex_unlock(&storage_io_lock);
        if (ret < 0) k_sleep(K_MSEC(CONFIG_POWER_LOGGER_SD_RETRY_DELAY_MS));
    }
}

int storage_sink_wait_startup(void)
{
    /* A missing/failing card must not prevent acquisition or web operation. */
    return k_sem_take(&storage_first_attempt, K_SECONDS(2));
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
    atomic_inc(&storage_sink_inflight);
    if (atomic_get(&power_logger_sinks_suspended) || atomic_get(&storage_sink_state) != STORAGE_RECORDING_RUNNING || !atomic_get(&storage_sink_ready)) {
        atomic_inc(&storage_sink_not_recording);
        atomic_dec(&storage_sink_inflight);
        return -EAGAIN;
    }
    int ret = k_msgq_put(&storage_sink_queue, record, K_NO_WAIT);
    if (ret < 0) atomic_inc(&storage_sink_drop_count);
    else {
        atomic_val_t depth = k_msgq_num_used_get(&storage_sink_queue);
        atomic_val_t old = atomic_get(&storage_sink_high_water);
        while (depth > old && !atomic_cas(&storage_sink_high_water, old, depth))
            old = atomic_get(&storage_sink_high_water);
    }
    atomic_dec(&storage_sink_inflight);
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
/* Shared recording control for UART maintenance and local Web API.
 * Timeout deliberately leaves admission stopped; resume after worker ACK. */
int storage_sink_pause(void)
{
    k_mutex_lock(&storage_control_lock, K_FOREVER);
    int ret;
    atomic_val_t st = atomic_get(&storage_sink_state);
    if (st == STORAGE_RECORDING_STOPPED) {
        ret = atomic_get(&storage_sink_pause_result);
    } else if (st == STORAGE_RECORDING_ROTATING) {
        ret = -EBUSY;
    } else {
        if (st == STORAGE_RECORDING_RUNNING) {
            k_sem_reset(&storage_pause_ack);
            atomic_set(&storage_sink_state, STORAGE_RECORDING_STOPPING);
        }
        ret = k_sem_take(&storage_pause_ack, K_SECONDS(5));
        if (!ret) ret = atomic_get(&storage_sink_pause_result);
    }
    k_mutex_unlock(&storage_control_lock);
    return ret;
}
int storage_sink_resume(void)
{
    k_mutex_lock(&storage_control_lock, K_FOREVER);
    int ret = 0;
    if (atomic_get(&storage_sink_state) != STORAGE_RECORDING_STOPPED) {
        ret = -EBUSY;
    } else {
        k_sem_reset(&storage_start_ack);
        atomic_set(&storage_start_waiter, 1);
        atomic_set(&storage_sink_state, STORAGE_RECORDING_RUNNING);
        ret = k_sem_take(&storage_start_ack, K_SECONDS(3));
        atomic_clear(&storage_start_waiter);
        if (!ret) ret = atomic_get(&storage_sink_start_result);
    }
    k_mutex_unlock(&storage_control_lock);
    return ret;
}
int storage_sink_rotate(void)
{
    k_mutex_lock(&storage_control_lock, K_FOREVER);
    int ret;
    atomic_val_t st = atomic_get(&storage_sink_state);
    if (st == STORAGE_RECORDING_STOPPED) {
        ret = -EAGAIN;
    } else if (st != STORAGE_RECORDING_RUNNING) {
        ret = -EBUSY;
    } else if (!atomic_get(&storage_sink_ready)) {
        ret = -ENODEV;
    } else {
        k_sem_reset(&storage_rotate_ack);
        atomic_set(&storage_sink_state, STORAGE_RECORDING_ROTATING);
        ret = k_sem_take(&storage_rotate_ack, K_SECONDS(5));
        if (!ret) ret = atomic_get(&storage_sink_rotate_result);
    }
    k_mutex_unlock(&storage_control_lock);
    return ret;
}

int storage_sink_flush(void)
{
    /* Sync only; callers must not treat this as a maintenance/drain ACK. */
    k_mutex_lock(&storage_io_lock, K_FOREVER);
    int ret = sync_stream(&power_log);
#if defined(CONFIG_GDL_MOTION_SOURCE)
    int motion_ret = sync_stream(&motion_log);
    if (!ret) ret = motion_ret;
#endif
    if (ret < 0) {
        storage_sink_close_file();
        atomic_set(&storage_sink_last_error, ret);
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

	status->ready = atomic_get(&storage_sink_ready) != 0;
	status->mounted = fs_status.mounted;
	status->file_open = status->ready;
	status->state = (enum storage_recording_state)atomic_get(&storage_sink_state);
	status->samples_written = atomic_get(&storage_sink_sample_count);
	status->samples_synced = atomic_get(&storage_sink_synced);
	status->not_recording = atomic_get(&storage_sink_not_recording);
	status->queue_high_water = atomic_get(&storage_sink_high_water);
	status->write_errors = atomic_get(&storage_sink_write_errors);
	status->close_errors = atomic_get(&storage_sink_close_errors);
	status->failed_records = atomic_get(&storage_sink_failed_records);
	status->uncommitted = atomic_get(&storage_sink_uncommitted);
	status->paused = status->state == STORAGE_RECORDING_STOPPED;
	status->queue_used = k_msgq_num_used_get(&storage_sink_queue);
	status->queue_drops = (uint32_t)atomic_get(&storage_sink_drop_count);
	status->last_error = atomic_get(&storage_sink_last_error);
	k_spinlock_key_t key = k_spin_lock(&status_meta_lock);
	status->free_bytes = status_free_bytes;
	status->total_bytes = status_total_bytes;
	memcpy(status->motion_file, status_motion_file, sizeof(status->motion_file));
	memcpy(status->power_file, status_power_file, sizeof(status->power_file));
	k_spin_unlock(&status_meta_lock, key);
	return 0;
}

#else

int storage_sink_init(void)
{
	return -ENOTSUP;
}

int storage_sink_wait_startup(void)
{
	return -ENOTSUP;
}

int storage_sink_pause(void)
{
	return -ENOTSUP;
}

int storage_sink_resume(void)
{
	return -ENOTSUP;
}

int storage_sink_rotate(void)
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

const char *storage_recording_state_str(enum storage_recording_state state)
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
