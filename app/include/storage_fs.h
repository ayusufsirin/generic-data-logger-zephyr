#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <zephyr/fs/fs.h>

#ifdef __cplusplus
extern "C" {
#endif

struct storage_fs_status {
	bool ready;
	bool mounted;
	bool remount_requested;
	uint32_t open_files;
	int last_error;
};

int storage_fs_init(void);
int storage_fs_ensure_ready(void);
int storage_fs_quiesce(void);
int storage_fs_stat(const char *path, struct fs_dirent *entry);
int storage_fs_open(struct fs_file_t *file, const char *path, fs_mode_t flags);
bool storage_fs_path_open(const char *path);
int storage_fs_close(struct fs_file_t *file);
ssize_t storage_fs_read(struct fs_file_t *file, void *data, size_t size);
ssize_t storage_fs_write(struct fs_file_t *file, const void *data, size_t size);
off_t storage_fs_tell(struct fs_file_t *file);
int storage_fs_truncate(struct fs_file_t *file, off_t length);
int storage_fs_sync(struct fs_file_t *file);
int storage_fs_opendir(struct fs_dir_t *dir, const char *path);
int storage_fs_readdir(struct fs_dir_t *dir, struct fs_dirent *entry);
int storage_fs_closedir(struct fs_dir_t *dir);
int storage_fs_statvfs(uint64_t *free_bytes, uint64_t *total_bytes);
void storage_fs_note_error(int error);
int storage_fs_get_status(struct storage_fs_status *status);
const char *storage_fs_mount_point(void);

#ifdef __cplusplus
}
#endif
