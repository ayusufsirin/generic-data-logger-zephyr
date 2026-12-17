#include "storage_fs.h"
#include <errno.h>
#include <string.h>
#include <strings.h>
#include <ff.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/util.h>

LOG_MODULE_REGISTER(power_logger_storage_fs, LOG_LEVEL_INF);
/* Only this module owns mount state. No socket operation under this mutex. */
#define MOUNT_POINT "/SD:"
#define MAX_HANDLES CONFIG_FS_FATFS_NUM_FILES
static FATFS fat_fs;
static struct fs_mount_t mount = {
    .type = FS_FATFS, .fs_data = &fat_fs, .storage_dev = (void *)"SD",
    .mnt_point = MOUNT_POINT, .flags = FS_MOUNT_FLAG_NO_FORMAT,
};
K_MUTEX_DEFINE(fs_lock);
static bool mounted, remount, quiesced;
static int last_error;
static unsigned dirs;
static struct { struct fs_file_t *file; char path[256]; } handles[MAX_HANDLES];
static unsigned count_locked(void)
{
    unsigned n = dirs;
    for (unsigned i = 0; i < MAX_HANDLES; ++i) n += handles[i].file != NULL;
    return n;
}
static int ready_locked(void)
{
    int ret;
    if (mounted && !remount) return 0;
    if (count_locked()) return -EBUSY;
    if (mounted) {
        ret = fs_unmount(&mount);
        if (ret < 0) { last_error = ret; return ret; }
        mounted = false;
    }
    ret = fs_mount(&mount);
    if (ret < 0) { last_error = ret; return ret; }
    mounted = true; remount = false; last_error = 0;
    LOG_INF("SD filesystem mounted at %s", MOUNT_POINT);
    return 0;
}
int storage_fs_init(void) { return 0; }
int storage_fs_ensure_ready(void)
{
    k_mutex_lock(&fs_lock, K_FOREVER);
    quiesced = false;
    int ret = ready_locked();
    k_mutex_unlock(&fs_lock);
    return ret;
}
int storage_fs_quiesce(void)
{
    k_mutex_lock(&fs_lock, K_FOREVER);
    quiesced = true;
    int ret = count_locked() ? -EBUSY : 0;
    if (!ret && mounted) {
        ret = fs_unmount(&mount);
        if (!ret) mounted = false;
        else { last_error = ret; remount = true; }
    }
    k_mutex_unlock(&fs_lock);
    return ret;
}
int storage_fs_stat(const char *path, struct fs_dirent *entry)
{
    if (!path || !entry) return -EINVAL;
    k_mutex_lock(&fs_lock, K_FOREVER);
    int ret = mounted && !remount && !quiesced ? 0 : -ENODEV;
    if (!ret) ret = fs_stat(path, entry);
    k_mutex_unlock(&fs_lock);
    return ret;
}
int storage_fs_open(struct fs_file_t *file, const char *path, fs_mode_t flags)
{
    if (!file || !path || strlen(path) >= sizeof(handles[0].path)) return -EINVAL;
    k_mutex_lock(&fs_lock, K_FOREVER);
    int ret = mounted && !remount && !quiesced ? 0 : -ENODEV;
    int slot = -1;
    if (ret) goto out;
    for (unsigned i = 0; i < MAX_HANDLES; ++i) {
        if (!handles[i].file) { if (slot < 0) slot = i; }
        else if (handles[i].file == file || !strcasecmp(handles[i].path, path)) {
            ret = -EBUSY; goto out;
        }
    }
    if (slot < 0) { ret = -EMFILE; goto out; }
    fs_file_t_init(file);
    ret = fs_open(file, path, flags);
    if (!ret) { handles[slot].file = file; strcpy(handles[slot].path, path); }
out:
    k_mutex_unlock(&fs_lock);
    return ret;
}
bool storage_fs_path_open(const char *path)
{
    bool found = false;
    k_mutex_lock(&fs_lock, K_FOREVER);
    for (unsigned i = 0; i < MAX_HANDLES; ++i) {
        if (handles[i].file && !strcasecmp(handles[i].path, path)) { found = true; break; }
    }
    k_mutex_unlock(&fs_lock);
    return found;
}
int storage_fs_close(struct fs_file_t *file)
{
    k_mutex_lock(&fs_lock, K_FOREVER);
    int ret = -EBADF;
    for (unsigned i = 0; i < MAX_HANDLES; ++i) {
        if (handles[i].file == file && file) {
            ret = fs_close(file);
            /* Zephyr releases the file object in its FatFS close implementation.
             * Record errors; never pretend the close was durable. */
            handles[i].file = NULL;
            if (ret < 0) { last_error = ret; remount = true; }
            break;
        }
    }
    k_mutex_unlock(&fs_lock);
    return ret;
}
ssize_t storage_fs_read(struct fs_file_t *file, void *data, size_t size)
{
    k_mutex_lock(&fs_lock, K_FOREVER);
    ssize_t ret = fs_read(file, data, size);
    k_mutex_unlock(&fs_lock);
    return ret;
}
ssize_t storage_fs_write(struct fs_file_t *file, const void *data, size_t size)
{
    k_mutex_lock(&fs_lock, K_FOREVER);
    ssize_t ret = fs_write(file, data, size);
    k_mutex_unlock(&fs_lock);
    return ret;
}
off_t storage_fs_tell(struct fs_file_t *file)
{
    k_mutex_lock(&fs_lock, K_FOREVER);
    off_t ret = fs_tell(file);
    k_mutex_unlock(&fs_lock);
    return ret;
}
int storage_fs_truncate(struct fs_file_t *file, off_t length)
{
    k_mutex_lock(&fs_lock, K_FOREVER);
    int ret = fs_truncate(file, length);
    k_mutex_unlock(&fs_lock);
    return ret;
}
int storage_fs_sync(struct fs_file_t *file)
{
    k_mutex_lock(&fs_lock, K_FOREVER);
    int ret = fs_sync(file);
    k_mutex_unlock(&fs_lock);
    return ret;
}
int storage_fs_opendir(struct fs_dir_t *dir, const char *path)
{
    k_mutex_lock(&fs_lock, K_FOREVER);
    int ret = mounted && !remount && !quiesced ? 0 : -ENODEV;
    if (!ret) { fs_dir_t_init(dir); ret = fs_opendir(dir, path); if (!ret) dirs++; }
    k_mutex_unlock(&fs_lock);
    return ret;
}
int storage_fs_readdir(struct fs_dir_t *dir, struct fs_dirent *entry)
{
    k_mutex_lock(&fs_lock, K_FOREVER);
    int ret = fs_readdir(dir, entry);
    k_mutex_unlock(&fs_lock);
    return ret;
}
int storage_fs_closedir(struct fs_dir_t *dir)
{
    k_mutex_lock(&fs_lock, K_FOREVER);
    int ret = fs_closedir(dir);
    if (dirs) dirs--;
    if (ret < 0) { last_error = ret; remount = true; }
    k_mutex_unlock(&fs_lock);
    return ret;
}
int storage_fs_statvfs(uint64_t *free_bytes, uint64_t *total_bytes)
{
    if (!free_bytes || !total_bytes) return -EINVAL;
    k_mutex_lock(&fs_lock, K_FOREVER);
    int ret = mounted && !remount && !quiesced ? 0 : -ENODEV;
    if (!ret) {
        struct fs_statvfs stat;
        ret = fs_statvfs(MOUNT_POINT, &stat);
        if (!ret) {
            *free_bytes = (uint64_t)stat.f_bfree * (uint64_t)stat.f_frsize;
            *total_bytes = (uint64_t)stat.f_blocks * (uint64_t)stat.f_frsize;
        }
    }
    k_mutex_unlock(&fs_lock);
    return ret;
}
void storage_fs_note_error(int error)
{
    if (error >= 0) return;
    k_mutex_lock(&fs_lock, K_FOREVER);
    last_error = error; remount = true;
    k_mutex_unlock(&fs_lock);
}
int storage_fs_get_status(struct storage_fs_status *status)
{
    if (!status) return -EINVAL;
    if (k_mutex_lock(&fs_lock, K_NO_WAIT) < 0) return -EAGAIN;
    *status = (struct storage_fs_status){ .ready = mounted && !remount && !quiesced,
        .mounted = mounted, .remount_requested = remount,
        .open_files = count_locked(), .last_error = last_error };
    k_mutex_unlock(&fs_lock);
    return 0;
}
const char *storage_fs_mount_point(void) { return MOUNT_POINT; }
