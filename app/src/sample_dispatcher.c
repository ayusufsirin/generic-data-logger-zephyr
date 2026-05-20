#include "sample_dispatcher.h"

#include "uart_sink.h"

#include <errno.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/util.h>

#if IS_ENABLED(CONFIG_POWER_LOGGER_SD_CSV)
#include "storage_sink.h"
#endif

#if IS_ENABLED(CONFIG_POWER_LOGGER_MQTT)
#include "mqtt_sink.h"
#endif

#if IS_ENABLED(CONFIG_POWER_LOGGER_WEB_STATUS)
#include "web_status.h"
#endif

LOG_MODULE_REGISTER(power_logger_dispatcher, LOG_LEVEL_INF);

int sample_dispatcher_init(void)
{
    int ret = 0;

#if IS_ENABLED(CONFIG_POWER_LOGGER_UART_SINK)
    ret = uart_sink_init();
    if (ret < 0) {
        return ret;
    }
#endif

#if IS_ENABLED(CONFIG_POWER_LOGGER_SD_CSV)
    ret = storage_sink_init();
    if (ret < 0) {
        LOG_ERR("storage sink init failed: %d", ret);
        return ret;
    }
#endif

#if IS_ENABLED(CONFIG_POWER_LOGGER_MQTT)
    ret = mqtt_sink_init();
    if (ret < 0) {
        LOG_ERR("mqtt sink init failed: %d", ret);
        return ret;
    }
#endif

#if IS_ENABLED(CONFIG_POWER_LOGGER_WEB_STATUS)
    ret = web_status_init();
    if (ret < 0) {
        LOG_ERR("web status init failed: %d", ret);
        return ret;
    }
#endif

    return 0;
}

int sample_dispatcher_dispatch(const struct power_sample *sample)
{
    if (sample == NULL) {
        return -EINVAL;
    }

    int first_error = 0;
    int ret;

#if IS_ENABLED(CONFIG_POWER_LOGGER_UART_SINK)
    ret = uart_sink_write(sample);
    if ((ret < 0) && (first_error == 0)) {
        first_error = ret;
    }
#endif

#if IS_ENABLED(CONFIG_POWER_LOGGER_SD_CSV)
    ret = storage_sink_write(sample);
    if ((ret < 0) && (first_error == 0)) {
        first_error = ret;
    }
#endif

#if IS_ENABLED(CONFIG_POWER_LOGGER_MQTT)
    ret = mqtt_sink_write(sample);
    if ((ret < 0) && (first_error == 0)) {
        first_error = ret;
    }
#endif

#if IS_ENABLED(CONFIG_POWER_LOGGER_WEB_STATUS)
    ret = web_status_update(sample);
    if ((ret < 0) && (first_error == 0)) {
        first_error = ret;
    }
#endif

    return first_error;
}

int sample_dispatcher_flush(void)
{
    int first_error = 0;
    int ret;

#if IS_ENABLED(CONFIG_POWER_LOGGER_UART_SINK)
    ret = uart_sink_flush();
    if ((ret < 0) && (first_error == 0)) {
        first_error = ret;
    }
#endif

#if IS_ENABLED(CONFIG_POWER_LOGGER_SD_CSV)
    ret = storage_sink_flush();
    if ((ret < 0) && (first_error == 0)) {
        first_error = ret;
    }
#endif

#if IS_ENABLED(CONFIG_POWER_LOGGER_MQTT)
    ret = mqtt_sink_flush();
    if ((ret < 0) && (first_error == 0)) {
        first_error = ret;
    }
#endif

#if IS_ENABLED(CONFIG_POWER_LOGGER_WEB_STATUS)
    ret = web_status_flush();
    if ((ret < 0) && (first_error == 0)) {
        first_error = ret;
    }
#endif

    return first_error;
}
