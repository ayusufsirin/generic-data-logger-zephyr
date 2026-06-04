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
int storage_fs_stat(const char *path, struct fs_dirent *entry);
int storage_fs_open(struct fs_file_t *file, const char *path, fs_mode_t flags);
int storage_fs_close(struct fs_file_t *file);
void storage_fs_note_error(int error);
int storage_fs_get_status(struct storage_fs_status *status);
const char *storage_fs_mount_point(void);

#ifdef __cplusplus
}
#endif
