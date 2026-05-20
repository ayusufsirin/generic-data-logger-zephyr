#include "mqtt_sink.h"

#include <errno.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/util.h>

LOG_MODULE_REGISTER(power_logger_mqtt_sink, LOG_LEVEL_INF);

int mqtt_sink_init(void)
{
    LOG_WRN("MQTT sink is a placeholder in this initial project version");
    return 0;
}

int mqtt_sink_write(const struct power_sample *sample)
{
    ARG_UNUSED(sample);
    return 0;
}

int mqtt_sink_flush(void)
{
    return 0;
}
