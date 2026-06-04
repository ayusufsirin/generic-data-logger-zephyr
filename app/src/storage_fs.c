#include "storage_fs.h"

#include <errno.h>
#include <stdbool.h>
#include <string.h>

#include <ff.h>
#include <zephyr/drivers/disk.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/storage/disk_access.h>
#include <zephyr/sys/util.h>

LOG_MODULE_REGISTER(power_logger_storage_fs, LOG_LEVEL_INF);

#if IS_ENABLED(CONFIG_POWER_LOGGER_SD_CSV) || IS_ENABLED(CONFIG_POWER_LOGGER_WEB_STATUS_SD_ASSETS)

#define STORAGE_FS_DISK_NAME  "SD"
#define STORAGE_FS_MOUNT_POINT "/SD:"

static FATFS fat_fs;
static struct fs_mount_t storage_mount = {
	.type = FS_FATFS,
	.fs_data = &fat_fs,
	.storage_dev = (void *)STORAGE_FS_DISK_NAME,
	.mnt_point = STORAGE_FS_MOUNT_POINT,
};

static struct k_mutex storage_fs_lock;
static bool storage_fs_initialized;
static bool storage_fs_mounted;
static bool storage_fs_remount_requested;
static bool storage_fs_diagnostics_logged;
static uint32_t storage_fs_open_count;
static int storage_fs_last_error;

static void storage_fs_log_sector_summary(uint32_t lba, const uint8_t *sector,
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

static void storage_fs_log_disk_diagnostics_once(void)
{
	uint32_t sector_count = 0U;
	uint32_t sector_size = 0U;
	static uint8_t sector_buf[512];
	int ret;

	if (storage_fs_diagnostics_logged) {
		return;
	}

	storage_fs_diagnostics_logged = true;

	ret = disk_access_ioctl(STORAGE_FS_DISK_NAME, DISK_IOCTL_CTRL_INIT, NULL);
	if (ret < 0) {
		LOG_WRN("SD raw init failed: %d", ret);
		return;
	}

	ret = disk_access_ioctl(STORAGE_FS_DISK_NAME, DISK_IOCTL_GET_SECTOR_COUNT,
				&sector_count);
	if (ret < 0) {
		LOG_WRN("SD sector count query failed: %d", ret);
		return;
	}

	ret = disk_access_ioctl(STORAGE_FS_DISK_NAME, DISK_IOCTL_GET_SECTOR_SIZE,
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

	ret = disk_access_read(STORAGE_FS_DISK_NAME, sector_buf, 0U, 1U);
	if (ret < 0) {
		LOG_WRN("SD sector 0 read failed: %d", ret);
		return;
	}

	storage_fs_log_sector_summary(0U, sector_buf, sector_size);

	if (sector_count > 2048U) {
		ret = disk_access_read(STORAGE_FS_DISK_NAME, sector_buf, 2048U, 1U);
		if (ret < 0) {
			LOG_WRN("SD sector 2048 read failed: %d", ret);
			goto out;
		}

		storage_fs_log_sector_summary(2048U, sector_buf, sector_size);
	}

out:
	ret = disk_access_ioctl(STORAGE_FS_DISK_NAME, DISK_IOCTL_CTRL_DEINIT, NULL);
	if (ret < 0) {
		LOG_WRN("SD raw deinit failed: %d", ret);
	}
}

static void storage_fs_init_once(void)
{
	if (storage_fs_initialized) {
		return;
	}

	k_mutex_init(&storage_fs_lock);
	storage_fs_initialized = true;
}

static int storage_fs_unmount_locked(void)
{
	int ret = 0;

	if (!storage_fs_mounted) {
		return 0;
	}

	ret = fs_unmount(&storage_mount);
	if ((ret < 0) && (ret != -EINVAL) && (ret != -ENODEV)) {
		LOG_WRN("SD unmount failed: %d", ret);
		return ret;
	}

	storage_fs_mounted = false;
	return 0;
}

static int storage_fs_mount_locked(void)
{
	int ret;

	if (storage_fs_open_count > 0U) {
		return -EBUSY;
	}

	if (storage_fs_mounted || storage_fs_remount_requested) {
		ret = storage_fs_unmount_locked();
		if (ret < 0) {
			storage_fs_last_error = ret;
			return ret;
		}
	}

	storage_fs_log_disk_diagnostics_once();

	ret = fs_mount(&storage_mount);
	if ((ret < 0) && (ret != -EBUSY)) {
		storage_fs_last_error = ret;
		return ret;
	}

	storage_fs_mounted = true;
	storage_fs_remount_requested = false;
	storage_fs_last_error = 0;
	LOG_INF("SD filesystem mounted at %s", STORAGE_FS_MOUNT_POINT);
	return 0;
}

int storage_fs_init(void)
{
	storage_fs_init_once();
	return 0;
}

int storage_fs_ensure_ready(void)
{
	int ret = 0;

	storage_fs_init_once();

	k_mutex_lock(&storage_fs_lock, K_FOREVER);
	if (storage_fs_mounted && !storage_fs_remount_requested) {
		k_mutex_unlock(&storage_fs_lock);
		return 0;
	}

	ret = storage_fs_mount_locked();
	k_mutex_unlock(&storage_fs_lock);
	return ret;
}

int storage_fs_stat(const char *path, struct fs_dirent *entry)
{
	int ret;

	if ((path == NULL) || (entry == NULL)) {
		return -EINVAL;
	}

	ret = storage_fs_ensure_ready();
	if (ret < 0) {
		return ret;
	}

	ret = fs_stat(path, entry);
	if ((ret < 0) && (ret != -ENOENT) && (ret != -ENOTDIR)) {
		k_mutex_lock(&storage_fs_lock, K_FOREVER);
		storage_fs_last_error = ret;
		k_mutex_unlock(&storage_fs_lock);
	}

	return ret;
}

int storage_fs_open(struct fs_file_t *file, const char *path, fs_mode_t flags)
{
	int ret;

	if ((file == NULL) || (path == NULL)) {
		return -EINVAL;
	}

	ret = storage_fs_ensure_ready();
	if (ret < 0) {
		return ret;
	}

	fs_file_t_init(file);
	ret = fs_open(file, path, flags);
	if ((ret < 0) && (ret != -ENOENT) && (ret != -ENOTDIR)) {
		k_mutex_lock(&storage_fs_lock, K_FOREVER);
		storage_fs_last_error = ret;
		k_mutex_unlock(&storage_fs_lock);
	}
	if (ret < 0) {
		return ret;
	}

	k_mutex_lock(&storage_fs_lock, K_FOREVER);
	storage_fs_open_count++;
	k_mutex_unlock(&storage_fs_lock);
	return 0;
}

int storage_fs_close(struct fs_file_t *file)
{
	int ret;

	if (file == NULL) {
		return -EINVAL;
	}

	ret = fs_close(file);

	k_mutex_lock(&storage_fs_lock, K_FOREVER);
	if (storage_fs_open_count > 0U) {
		storage_fs_open_count--;
	}

	if (storage_fs_remount_requested && (storage_fs_open_count == 0U)) {
		(void)storage_fs_unmount_locked();
	}
	k_mutex_unlock(&storage_fs_lock);

	return ret;
}

void storage_fs_note_error(int error)
{
	if (error >= 0) {
		return;
	}

	storage_fs_init_once();

	k_mutex_lock(&storage_fs_lock, K_FOREVER);
	storage_fs_last_error = error;
	storage_fs_remount_requested = true;

	if (storage_fs_open_count == 0U) {
		(void)storage_fs_unmount_locked();
	}
	k_mutex_unlock(&storage_fs_lock);
}

int storage_fs_get_status(struct storage_fs_status *status)
{
	if (status == NULL) {
		return -EINVAL;
	}

	storage_fs_init_once();

	k_mutex_lock(&storage_fs_lock, K_FOREVER);
	status->ready = storage_fs_mounted && !storage_fs_remount_requested;
	status->mounted = storage_fs_mounted;
	status->remount_requested = storage_fs_remount_requested;
	status->open_files = storage_fs_open_count;
	status->last_error = storage_fs_last_error;
	k_mutex_unlock(&storage_fs_lock);
	return 0;
}

const char *storage_fs_mount_point(void)
{
	return STORAGE_FS_MOUNT_POINT;
}

#else

int storage_fs_init(void)
{
	return -ENOTSUP;
}

int storage_fs_ensure_ready(void)
{
	return -ENOTSUP;
}

int storage_fs_stat(const char *path, struct fs_dirent *entry)
{
	ARG_UNUSED(path);
	ARG_UNUSED(entry);
	return -ENOTSUP;
}

int storage_fs_open(struct fs_file_t *file, const char *path, fs_mode_t flags)
{
	ARG_UNUSED(file);
	ARG_UNUSED(path);
	ARG_UNUSED(flags);
	return -ENOTSUP;
}

int storage_fs_close(struct fs_file_t *file)
{
	ARG_UNUSED(file);
	return -ENOTSUP;
}

void storage_fs_note_error(int error)
{
	ARG_UNUSED(error);
}

int storage_fs_get_status(struct storage_fs_status *status)
{
	ARG_UNUSED(status);
	return -ENOTSUP;
}

const char *storage_fs_mount_point(void)
{
	return "";
}

#endif
