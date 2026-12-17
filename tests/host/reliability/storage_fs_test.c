/* Tests the production storage_fs.c against deliberately faulted FS APIs.
 * Not an emulator of FatFS, ESP32 scheduling or SD hardware. */
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdbool.h>
#include <zephyr/kernel.h>
#include "storage_fs.h"
#include "storage_policy.h"
extern struct k_mutex fs_lock;
static int mounts, unmounts, open_count, dirs, mount_result, unmount_result, close_result, sync_result, statvfs_result;
static bool mounted, short_write;
static void locked(void){assert(fs_lock.held);}
int fs_mount(struct fs_mount_t *m){locked();assert(m->flags & FS_MOUNT_FLAG_NO_FORMAT);mounts++;if(mount_result)return mount_result;assert(!mounted);mounted=true;return 0;}
int fs_unmount(struct fs_mount_t *m){locked();(void)m;unmounts++;assert(!open_count&&!dirs);if(unmount_result)return unmount_result;assert(mounted);mounted=false;return 0;}
int fs_stat(const char *p,struct fs_dirent *e){locked();assert(mounted);(void)p;e->size=10;return 0;}
int fs_statvfs(const char *p,struct fs_statvfs *s){locked();assert(mounted);(void)p;if(statvfs_result)return statvfs_result;s->f_bsize=512;s->f_frsize=4096;s->f_blocks=1000;s->f_bfree=250;return 0;}
int fs_open(struct fs_file_t *f,const char *p,fs_mode_t mode){locked();assert(mounted);(void)p;(void)mode;f->open=1;open_count++;return 0;}
int fs_close(struct fs_file_t *f){locked();assert(f->open);f->open=0;open_count--;return close_result;}
ssize_t fs_read(struct fs_file_t *f,void *p,size_t n){locked();assert(f->open);memset(p,0,n);return (ssize_t)n;}
ssize_t fs_write(struct fs_file_t *f,const void *p,size_t n){locked();assert(f->open);(void)p;size_t w=short_write?n/2:n;f->pos+=(off_t)w;return (ssize_t)w;}
off_t fs_tell(struct fs_file_t *f){locked();return f->pos;}
int fs_truncate(struct fs_file_t *f,off_t n){locked();f->pos=n;return 0;}
int fs_sync(struct fs_file_t *f){locked();assert(f->open);return sync_result;}
int fs_opendir(struct fs_dir_t *d,const char *p){locked();assert(mounted);(void)p;d->open=1;dirs++;return 0;}
int fs_readdir(struct fs_dir_t *d,struct fs_dirent *e){locked();assert(d->open);e->name[0]=0;return 0;}
int fs_closedir(struct fs_dir_t *d){locked();assert(d->open);d->open=0;dirs--;return 0;}
int main(void){
    struct fs_file_t writer,reader;struct fs_dir_t dir;struct fs_dirent e;struct storage_fs_status s;
    assert(storage_fs_init()==0);
    assert(storage_fs_open(&reader,"/SD:/motion_0001.csv",FS_O_READ)==-ENODEV&&mounts==0);
    mount_result=-EIO;assert(storage_fs_ensure_ready()==-EIO);assert(mounts==1&&!mounted);
    mount_result=-EBUSY;assert(storage_fs_ensure_ready()==-EBUSY);assert(!mounted);
    mount_result=0;assert(storage_fs_ensure_ready()==0&&mounts==3&&mounted);
    assert(storage_fs_open(&writer,"/SD:/motion_0001.csv",FS_O_CREATE|FS_O_WRITE)==0);
    assert(storage_fs_path_open("/SD:/MOTION_0001.CSV"));
    assert(storage_fs_open(&reader,"/SD:/MOTION_0001.CSV",FS_O_READ)==-EBUSY);
    assert(storage_fs_open(&reader,"/SD:/motion_0002.csv",FS_O_READ)==0);
    assert(storage_fs_opendir(&dir,"/SD:")==0);
    assert(storage_fs_get_status(&s)==0&&s.open_files==3);
    assert(storage_fs_write(&writer,"1234",4)==4);assert(storage_fs_tell(&writer)==4);
    short_write=true;assert(storage_fs_write(&writer,"abcd",4)==2);assert(storage_fs_truncate(&writer,4)==0);
    sync_result=-EIO;assert(storage_fs_sync(&writer)==-EIO);sync_result=0;
    storage_fs_note_error(-EIO);assert(storage_fs_ensure_ready()==-EBUSY&&unmounts==0);
    assert(storage_fs_close(&writer)==0);assert(storage_fs_close(&reader)==0);
    assert(storage_fs_ensure_ready()==-EBUSY);assert(storage_fs_closedir(&dir)==0);
    unmount_result=-EIO;assert(storage_fs_ensure_ready()==-EIO&&mounted);
    unmount_result=0;assert(storage_fs_ensure_ready()==0&&mounts==4);
    assert(storage_fs_open(&reader,"/SD:/log_0001.csv",FS_O_READ)==0);
    assert(storage_fs_quiesce()==-EBUSY);assert(storage_fs_stat("/SD:/log_0002.csv",&e)==-ENODEV);
    close_result=-EIO;assert(storage_fs_close(&reader)==-EIO);assert(storage_fs_close(&reader)==-EBADF);
    close_result=0;assert(storage_fs_quiesce()==0&&!mounted);
    uint64_t free_b=1, total_b=1;
    assert(storage_fs_statvfs(&free_b,&total_b)==-ENODEV);
    assert(storage_fs_open(&reader,"/SD:/log_0001.csv",FS_O_READ)==-ENODEV);
    assert(storage_fs_ensure_ready()==0&&mounted);
    assert(storage_fs_statvfs(&free_b,&total_b)==0&&free_b==250ULL*4096ULL&&total_b==1000ULL*4096ULL);
    statvfs_result=-EIO;assert(storage_fs_statvfs(&free_b,&total_b)==-EIO);statvfs_result=0;
    assert(gdl_log_name("log_0001.csv")&&gdl_log_name("motion_012345.csv"));
    assert(!gdl_log_name(NULL)&&!gdl_log_name("")&&!gdl_log_name("log_1.csv"));
    assert(!gdl_log_name("../motion_0001.csv")&&!gdl_log_name("log_0001.csv/../x"));
    assert(!gdl_log_name("motion_0001.csv?x")&&!gdl_log_name("log_0001.csv\""));
    assert(!gdl_sync_due(0,50,99999,1000));assert(!gdl_sync_due(49,50,999,1000));
    assert(gdl_sync_due(50,50,1,1000));assert(gdl_sync_due(1,50,1000,1000));
    puts("PASS: production storage lifecycle with mock FS; no-format, exclusive paths, remount/close/unmount faults, sync policy, strict log names");
}
