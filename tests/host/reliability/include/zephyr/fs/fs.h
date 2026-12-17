#pragma once
#include <sys/types.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#define FS_FATFS 1
#define FS_MOUNT_FLAG_NO_FORMAT 1
#define FS_O_READ 1
#define FS_O_WRITE 2
#define FS_O_CREATE 16
#define FS_DIR_ENTRY_FILE 0
typedef unsigned fs_mode_t;
struct fs_mount_t { int type; void *fs_data,*storage_dev; const char *mnt_point; unsigned flags; };
struct fs_file_t { int open; off_t pos; };
struct fs_dir_t { int open; };
struct fs_dirent { int type; char name[256]; size_t size; };
struct fs_statvfs { unsigned long f_bsize, f_frsize, f_blocks, f_bfree; };
static inline void fs_file_t_init(struct fs_file_t *f) { memset(f,0,sizeof(*f)); }
static inline void fs_dir_t_init(struct fs_dir_t *d) { memset(d,0,sizeof(*d)); }
int fs_mount(struct fs_mount_t *m); int fs_unmount(struct fs_mount_t *m);
int fs_stat(const char *path,struct fs_dirent *e);
int fs_statvfs(const char *path,struct fs_statvfs *stat);
int fs_open(struct fs_file_t *f,const char *p,fs_mode_t flags); int fs_close(struct fs_file_t *f);
ssize_t fs_read(struct fs_file_t *f,void *p,size_t n); ssize_t fs_write(struct fs_file_t *f,const void *p,size_t n);
off_t fs_tell(struct fs_file_t *f); int fs_truncate(struct fs_file_t *f,off_t n); int fs_sync(struct fs_file_t *f);
int fs_opendir(struct fs_dir_t *d,const char *p); int fs_readdir(struct fs_dir_t *d,struct fs_dirent *e); int fs_closedir(struct fs_dir_t *d);
