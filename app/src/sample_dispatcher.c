#include "sample_dispatcher.h"

#include "uart_sink.h"

#include <errno.h>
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

atomic_t power_logger_sinks_suspended = ATOMIC_INIT(0);

int sample_dispatcher_init(void)
{
	int ret = 0;

#if IS_ENABLED(CONFIG_POWER_LOGGER_UART_SINK)
	ret = uart_sink_init();
	if (ret < 0) {
		LOG_ERR("UART sink init failed: %d", ret);
	}
#endif

#if IS_ENABLED(CONFIG_POWER_LOGGER_SD_CSV)
	ret = storage_sink_init();
	if (ret < 0) {
		LOG_ERR("storage sink init failed: %d", ret);
	}
#endif

#if IS_ENABLED(CONFIG_POWER_LOGGER_MQTT)
	ret = mqtt_sink_init();
	if (ret < 0) {
		LOG_ERR("mqtt sink init failed: %d", ret);
	}
#endif

#if IS_ENABLED(CONFIG_POWER_LOGGER_WEB_STATUS)
	ret = web_status_init();
	if (ret < 0) {
		LOG_ERR("web status init failed: %d", ret);
	}
#endif

	/* Optional sink failures must not prevent acquisition. */
	ARG_UNUSED(ret);
	return 0;
}

int sample_dispatcher_dispatch(const struct power_sample *sample)
{
	if (sample == NULL) {
		return -EINVAL;
	}

#if IS_ENABLED(CONFIG_POWER_LOGGER_UART_SINK)
	(void)uart_sink_write(sample);
#endif

#if IS_ENABLED(CONFIG_POWER_LOGGER_SD_CSV)
	(void)storage_sink_write(sample);
#endif

#if IS_ENABLED(CONFIG_POWER_LOGGER_MQTT)
	(void)mqtt_sink_write(sample);
#endif

#if IS_ENABLED(CONFIG_POWER_LOGGER_WEB_STATUS)
	(void)web_status_update(sample);
#endif

	return 0;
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

#if defined(CONFIG_GDL_MOTION_SOURCE)
int sample_dispatcher_dispatch_motion(const struct motion_sample *sample)
{
    if (!sample) return -EINVAL;
#if IS_ENABLED(CONFIG_POWER_LOGGER_SD_CSV)
    (void)storage_sink_write_motion(sample);
#endif
#if IS_ENABLED(CONFIG_POWER_LOGGER_MQTT)
    (void)mqtt_sink_write_motion(sample);
#endif
#if IS_ENABLED(CONFIG_POWER_LOGGER_WEB_STATUS)
    (void)web_status_update_motion(sample);
#endif
    return 0;
}
#endif
