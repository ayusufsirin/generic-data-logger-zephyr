#include "storage_sink.h"

#include "format_utils.h"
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

K_MSGQ_DEFINE(storage_sink_queue, sizeof(struct power_sample),
	      CONFIG_POWER_LOGGER_SD_QUEUE_DEPTH, 4);
K_THREAD_STACK_DEFINE(storage_sink_thread_stack, STORAGE_THREAD_STACK_SIZE);
static struct k_thread storage_sink_thread_data;
static struct fs_file_t storage_log_file;
static bool storage_sink_started;
static bool storage_sink_file_open;
static bool storage_sink_ready;
static uint32_t storage_sink_drop_count;
static uint32_t storage_sink_sample_count;
static int storage_sink_last_error;

static int storage_write_all(const char *data, size_t len)
{
	ssize_t written = fs_write(&storage_log_file, data, len);

	if (written < 0) {
		return (int)written;
	}

	return ((size_t)written == len) ? 0 : -EIO;
}

static int storage_write_header(void)
{
	static const char header[] =
		"time_ms,voltage_v,current_a,power_w,mah,wh,raw_current_mv,raw_voltage_mv\n";

	return storage_write_all(header, sizeof(header) - 1);
}

static void storage_sink_close_file(void)
{
	if (!storage_sink_file_open) {
		return;
	}

	(void)storage_fs_close(&storage_log_file);
	storage_sink_file_open = false;
	storage_sink_ready = false;
}

static int storage_sink_open_log_file(void)
{
	struct fs_dirent stat;
	bool write_header = false;
	int ret;

	ret = storage_fs_ensure_ready();
	if (ret < 0) {
		return ret;
	}

	int index = 1;
	struct fs_file_t idx_file;
	static char path_buf[128];
	
	snprintk(path_buf, sizeof(path_buf), "/SD:/log_index.txt");
	ret = storage_fs_open(&idx_file, path_buf, FS_O_READ);
	if (ret == 0) {
		char buf[16] = {0};
		fs_read(&idx_file, buf, sizeof(buf) - 1);
		storage_fs_close(&idx_file);
		index = atoi(buf) + 1;
	}

	ret = storage_fs_open(&idx_file, path_buf, FS_O_CREATE | FS_O_WRITE);
	if (ret == 0) {
		char buf[16];
		int len = snprintk(buf, sizeof(buf), "%d", index);
		fs_write(&idx_file, buf, len);
		storage_fs_close(&idx_file);
	}

	snprintk(path_buf, sizeof(path_buf), "/SD:/log_%04d.csv", index);

	ret = storage_fs_stat(path_buf, &stat);
	if (ret == -ENOENT) {
		write_header = true;
	} else if ((ret == 0) && (stat.size == 0U)) {
		write_header = true;
	} else if (ret < 0) {
		return ret;
	}

	ret = storage_fs_open(&storage_log_file, path_buf,
			      FS_O_CREATE | FS_O_WRITE | FS_O_APPEND);
	if (ret < 0) {
		return ret;
	}

	storage_sink_file_open = true;

	if (write_header) {
		ret = storage_write_header();
		if (ret < 0) {
			storage_sink_close_file();
			storage_fs_note_error(ret);
			return ret;
		}

		ret = fs_sync(&storage_log_file);
		if (ret < 0) {
			storage_sink_close_file();
			storage_fs_note_error(ret);
			return ret;
		}
	}

	storage_sink_ready = true;
	storage_sink_last_error = 0;
	LOG_INF("CSV sink opened: %s", path_buf);
	return 0;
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

	ret = storage_write_all(line, (size_t)len);
	if (ret < 0) {
		return ret;
	}

	storage_sink_sample_count++;

	if ((CONFIG_POWER_LOGGER_CSV_SYNC_EVERY_N_SAMPLES > 0) &&
	    ((storage_sink_sample_count %
	      CONFIG_POWER_LOGGER_CSV_SYNC_EVERY_N_SAMPLES) == 0U)) {
		ret = fs_sync(&storage_log_file);
		if (ret < 0) {
			return ret;
		}
	}

	if ((CONFIG_POWER_LOGGER_SD_PROGRESS_EVERY_N_SAMPLES > 0) &&
	    ((storage_sink_sample_count %
	      CONFIG_POWER_LOGGER_SD_PROGRESS_EVERY_N_SAMPLES) == 0U)) {
		LOG_INF("SD samples written: %lu",
			(unsigned long)storage_sink_sample_count);

		if (storage_sink_drop_count > 0U) {
			LOG_WRN("SD queue drops: %lu",
				(unsigned long)storage_sink_drop_count);
		}
	}

	return 0;
}

static void storage_sink_thread_entry(void *arg1, void *arg2, void *arg3)
{
	struct power_sample sample;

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
			ret = storage_sink_open_log_file();
			if (ret < 0) {
				storage_sink_last_error = ret;
				LOG_WRN("SD mount/open failed: %d", ret);
				k_sleep(K_MSEC(CONFIG_POWER_LOGGER_SD_RETRY_DELAY_MS));
				continue;
			}
		}

		(void)k_msgq_get(&storage_sink_queue, &sample, K_FOREVER);

		ret = storage_sink_write_sample(&sample);
		if (ret < 0) {
			storage_sink_last_error = ret;
			LOG_ERR("SD write failed: %d", ret);
			storage_sink_close_file();
			storage_fs_note_error(ret);
			k_sleep(K_MSEC(CONFIG_POWER_LOGGER_SD_RETRY_DELAY_MS));
		}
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

int storage_sink_write(const struct power_sample *sample)
{
	int ret;

	if (sample == NULL) {
		return -EINVAL;
	}

	ret = k_msgq_put(&storage_sink_queue, sample, K_NO_WAIT);
	if (ret < 0) {
		storage_sink_drop_count++;
	}

	return 0;
}

int storage_sink_flush(void)
{
	int ret;

	if (!storage_sink_ready || !storage_sink_file_open) {
		return 0;
	}

	ret = fs_sync(&storage_log_file);
	if (ret < 0) {
		storage_sink_last_error = ret;
		storage_sink_close_file();
		storage_fs_note_error(ret);
	}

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
	status->file_open = storage_sink_file_open;
	status->samples_written = storage_sink_sample_count;
	status->queue_drops = storage_sink_drop_count;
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
