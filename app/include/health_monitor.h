#pragma once
#include <stdint.h>
#include <zephyr/sys/util.h>
#if IS_ENABLED(CONFIG_GDL_PROGRESS_WATCHDOG)
int health_monitor_init(void);
int health_monitor_watch(uint32_t timeout_ms, const char *name);
void health_monitor_feed(int channel);
uint32_t health_monitor_faults(void);
#else
static inline int health_monitor_init(void){return 0;}
static inline int health_monitor_watch(uint32_t timeout_ms,const char *name){(void)timeout_ms;(void)name;return -1;}
static inline void health_monitor_feed(int channel){(void)channel;}
static inline uint32_t health_monitor_faults(void){return 0;}
#endif
