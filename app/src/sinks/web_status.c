#include "web_status.h"

#include <errno.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/util.h>

LOG_MODULE_REGISTER(power_logger_web_status, LOG_LEVEL_INF);

int web_status_init(void)
{
    LOG_WRN("Web status sink is a placeholder in this initial project version");
    return 0;
}

int web_status_update(const struct power_sample *sample)
{
    ARG_UNUSED(sample);
    return 0;
}

int web_status_flush(void)
{
    return 0;
}
