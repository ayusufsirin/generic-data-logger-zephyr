#include "health_monitor.h"
#include <stdbool.h>
#include <zephyr/task_wdt/task_wdt.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/atomic.h>
LOG_MODULE_REGISTER(gdl_health, LOG_LEVEL_INF);
static atomic_t faults;
static bool initialized;
/* Invoked by the native timer; keep ISR work bounded. No auto-reset loop. */
static void stalled(int channel, void *name)
{
    atomic_or(&faults, BIT(channel));
    LOG_ERR("Sampler progress timeout: %s", (const char *)name);
}
int health_monitor_init(void)
{
    int ret = task_wdt_init(NULL);
    initialized = ret == 0;
    return ret;
}
int health_monitor_watch(uint32_t timeout_ms,const char *name)
{
    return initialized ? task_wdt_add(timeout_ms,stalled,(void *)name) : -1;
}
void health_monitor_feed(int channel)
{
    if (channel >= 0) (void)task_wdt_feed(channel);
}
uint32_t health_monitor_faults(void) { return (uint32_t)atomic_get(&faults); }
