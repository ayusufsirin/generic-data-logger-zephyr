#include "storage_sink.h"

#include "format_utils.h"

#include <errno.h>
#include <stdbool.h>
#include <string.h>

#include <ff.h>
#include <zephyr/drivers/disk.h>
#include <zephyr/fs/fs.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/storage/disk_access.h>

LOG_MODULE_REGISTER(power_logger_storage_sink, LOG_LEVEL_INF);

#if IS_ENABLED(CONFIG_POWER_LOGGER_SD_CSV)

#define SD_DISK_NAME             "SD"
#define SD_MOUNT_POINT           "/SD:"
#define STORAGE_THREAD_STACK_SIZE 4096
#define STORAGE_THREAD_PRIORITY   4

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
static bool storage_sink_diagnostics_logged;
static uint32_t storage_sink_drop_count;
static uint32_t storage_sink_sample_count;
static int storage_sink_last_error;

static void storage_sink_log_sector_summary(uint32_t lba, const uint8_t *sector,
					    uint32_t sector_size)
{
	bool all_zero = true;
	bool all_ff = true;

	for (uint32_t i = 0; i < sector_size; i++) {
		if (sector[i] != 0x00U) {
			all_zero = false;
		}

		if (sector[i] != 0xFFU) {
			all_ff = false;
		}
	}

	if (sector_size >= 512U) {
		LOG_WRN("SD sector %lu sig=%02x%02x zero=%d ff=%d first=%02x%02x%02x%02x",
			(unsigned long)lba, sector[510], sector[511], all_zero, all_ff,
			sector[0], sector[1], sector[2], sector[3]);
	} else {
		LOG_WRN("SD sector %lu size=%lu zero=%d ff=%d first=%02x%02x%02x%02x",
			(unsigned long)lba, (unsigned long)sector_size, all_zero, all_ff,
			sector[0], sector[1], sector[2], sector[3]);
	}
}

static void storage_sink_log_disk_diagnostics_once(void)
{
	uint32_t sector_count = 0U;
	uint32_t sector_size = 0U;
	static uint8_t sector_buf[512];
	int ret;

	if (storage_sink_diagnostics_logged) {
		return;
	}

	storage_sink_diagnostics_logged = true;

	ret = disk_access_ioctl(SD_DISK_NAME, DISK_IOCTL_CTRL_INIT, NULL);
	if (ret < 0) {
		LOG_WRN("SD raw init failed: %d", ret);
		return;
	}

	ret = disk_access_ioctl(SD_DISK_NAME, DISK_IOCTL_GET_SECTOR_COUNT,
				&sector_count);
	if (ret < 0) {
		LOG_WRN("SD sector count query failed: %d", ret);
		return;
	}

	ret = disk_access_ioctl(SD_DISK_NAME, DISK_IOCTL_GET_SECTOR_SIZE,
				&sector_size);
	if (ret < 0) {
		LOG_WRN("SD sector size query failed: %d", ret);
		return;
	}

	LOG_WRN("SD geometry: sectors=%lu size=%lu",
		(unsigned long)sector_count, (unsigned long)sector_size);

	if (sector_size > sizeof(sector_buf)) {
		LOG_WRN("SD sector size %lu exceeds probe buffer %zu",
			(unsigned long)sector_size, sizeof(sector_buf));
		return;
	}

	ret = disk_access_read(SD_DISK_NAME, sector_buf, 0U, 1U);
	if (ret < 0) {
		LOG_WRN("SD sector 0 read failed: %d", ret);
		return;
	}

	storage_sink_log_sector_summary(0U, sector_buf, sector_size);

	if (sector_count > 2048U) {
		ret = disk_access_read(SD_DISK_NAME, sector_buf, 2048U, 1U);
		if (ret < 0) {
			LOG_WRN("SD sector 2048 read failed: %d", ret);
			goto out;
		}

		storage_sink_log_sector_summary(2048U, sector_buf, sector_size);
	}

out:
	ret = disk_access_ioctl(SD_DISK_NAME, DISK_IOCTL_CTRL_DEINIT, NULL);
	if (ret < 0) {
		LOG_WRN("SD raw deinit failed: %d", ret);
	}
}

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
}

static int storage_sink_mount_and_open(void)
{
	struct fs_dirent stat;
	bool write_header = false;
	int ret;

	fs_file_t_init(&storage_log_file);
	storage_sink_log_disk_diagnostics_once();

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
	storage_sink_last_error = 0;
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
				storage_sink_last_error = ret;
				LOG_WRN("SD mount/open failed: %d", ret);
				storage_sink_reset_state();
				k_sleep(K_MSEC(CONFIG_POWER_LOGGER_SD_RETRY_DELAY_MS));
				continue;
			}
		}

		(void)k_msgq_get(&storage_sink_queue, &sample, K_FOREVER);

			ret = storage_sink_write_sample(&sample);
			if (ret < 0) {
				storage_sink_last_error = ret;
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

int storage_sink_get_status(struct storage_sink_status *status)
{
	if (status == NULL) {
		return -EINVAL;
	}

	status->ready = storage_sink_ready;
	status->mounted = storage_sink_mounted;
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
