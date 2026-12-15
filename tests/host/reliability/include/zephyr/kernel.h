#pragma once
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#define K_FOREVER (-1)
#define K_NO_WAIT 0
#define CONFIG_FS_FATFS_NUM_FILES 4
struct k_mutex { bool held; };
#define K_MUTEX_DEFINE(n) struct k_mutex n = {0}
static inline int k_mutex_lock(struct k_mutex *m, int t) { if (m->held && t == K_NO_WAIT) return -EBUSY; assert(!m->held); m->held=true;return 0; }
static inline int k_mutex_unlock(struct k_mutex *m) {assert(m->held);m->held=false;return 0;}
