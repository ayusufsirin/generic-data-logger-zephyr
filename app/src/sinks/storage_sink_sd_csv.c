#include "storage_sink.h"

#include "format_utils.h"

#include <errno.h>
#include <stdbool.h>
#include <string.h>

#include <ff.h>
#include <zephyr/fs/fs.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(power_logger_storage_sink, LOG_LEVEL_INF);

#if IS_ENABLED(CONFIG_POWER_LOGGER_SD_CSV)

#define SD_DISK_NAME             "SD"
#define SD_MOUNT_POINT           "/SD:"
#define STORAGE_THREAD_STACK_SIZE 4096
#define STORAGE_THREAD_PRIORITY   5

static FATFS fat_fs;
static struct fs_mount_t storage_mount = {
	.type = FS_FATFS,
	.fs_data = &fat_fs,
	.storage_dev = (void *)SD_DISK_NAME,
	.mnt_point = SD_MOUNT_POINT,
};

K_MSGQ_DEFINE(storage_sink_queue, sizeof(struct power_sample),
	      CONFIG_POWER_LOGGER_SD_QUEUE_DEPTH, 4);
K_THREAD_STACK_DEFINE(storage_sink_thread_stack, STORAGE_THREAD_STACK_SIZE);
static struct k_thread storage_sink_thread_data;
static struct fs_file_t storage_log_file;
static bool storage_sink_started;
static bool storage_sink_mounted;
static bool storage_sink_file_open;
static bool storage_sink_ready;
static uint32_t storage_sink_drop_count;
static uint32_t storage_sink_sample_count;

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

static void storage_sink_reset_state(void)
{
	if (storage_sink_file_open) {
		(void)fs_close(&storage_log_file);
		storage_sink_file_open = false;
	}

	if (storage_sink_mounted) {
		(void)fs_unmount(&storage_mount);
		storage_sink_mounted = false;
	}

	storage_sink_ready = false;
	storage_sink_sample_count = 0U;
}

static int storage_sink_mount_and_open(void)
{
	struct fs_dirent stat;
	bool write_header = false;
	int ret;

	fs_file_t_init(&storage_log_file);

	ret = fs_mount(&storage_mount);
	if ((ret < 0) && (ret != -EBUSY)) {
		return ret;
	}

	storage_sink_mounted = true;

	ret = fs_stat(CONFIG_POWER_LOGGER_CSV_PATH, &stat);
	if (ret == -ENOENT) {
		write_header = true;
	} else if ((ret == 0) && (stat.size == 0U)) {
		write_header = true;
	} else if (ret < 0) {
		return ret;
	}

	ret = fs_open(&storage_log_file, CONFIG_POWER_LOGGER_CSV_PATH,
		      FS_O_CREATE | FS_O_WRITE | FS_O_APPEND);
	if (ret < 0) {
		return ret;
	}

	storage_sink_file_open = true;

	if (write_header) {
		ret = storage_write_header();
		if (ret < 0) {
			return ret;
		}

		ret = fs_sync(&storage_log_file);
		if (ret < 0) {
			return ret;
		}
	}

	storage_sink_ready = true;
	LOG_INF("CSV sink opened: %s", CONFIG_POWER_LOGGER_CSV_PATH);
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
			storage_sink_drop_count = 0U;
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

		if (!storage_sink_ready) {
			ret = storage_sink_mount_and_open();
			if (ret < 0) {
				LOG_WRN("SD mount/open failed: %d", ret);
				storage_sink_reset_state();
				k_sleep(K_MSEC(CONFIG_POWER_LOGGER_SD_RETRY_DELAY_MS));
				continue;
			}
		}

		(void)k_msgq_get(&storage_sink_queue, &sample, K_FOREVER);

		ret = storage_sink_write_sample(&sample);
		if (ret < 0) {
			LOG_ERR("SD write failed: %d", ret);
			storage_sink_reset_state();
			k_sleep(K_MSEC(CONFIG_POWER_LOGGER_SD_RETRY_DELAY_MS));
		}
	}
}

int storage_sink_init(void)
{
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
	if (!storage_sink_ready || !storage_sink_file_open) {
		return 0;
	}

	return fs_sync(&storage_log_file);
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

#endif
