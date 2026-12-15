#include "activity_led.h"
#include "sampler.h"
#include "motion_sampler.h"
#include "sample_dispatcher.h"
#include "wifi_ap.h"
#include "storage_sink.h"
#include "health_monitor.h"

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/util.h>
#include <zephyr/sys/atomic.h>

#if IS_ENABLED(CONFIG_IMG_MANAGER)
#include <zephyr/dfu/mcuboot.h>
#endif

LOG_MODULE_REGISTER(power_logger_main, LOG_LEVEL_INF);

#if defined(CONFIG_GDL_POWER_SOURCE)
atomic_t g_calibrate_request = ATOMIC_INIT(0);

void power_logger_request_calibration(void)
{
	atomic_set(&g_calibrate_request, 1);
}


#define SAMPLER_THREAD_STACK_SIZE 3072
#define SAMPLER_THREAD_PRIORITY   4

K_THREAD_STACK_DEFINE(sampler_thread_stack, SAMPLER_THREAD_STACK_SIZE);
static struct k_thread sampler_thread_data;

static void sampler_thread_entry(void *arg1, void *arg2, void *arg3)
{
	struct sampler_context *sampler = arg1;

	ARG_UNUSED(arg2);
	ARG_UNUSED(arg3);

	int64_t next = k_uptime_get();
    int watchdog_channel = health_monitor_watch(30000, "power");
	while (true) {
		if (atomic_cas(&g_calibrate_request, 1, 0)) {
			LOG_INF("Calibration requested via API");
			sampler_calibrate_current_zero(sampler);
			energy_meter_init(&sampler->energy);
		}

		struct power_sample sample;
		int ret;

		ret = sampler_sample_once(sampler, &sample);
		if (ret < 0) {
			LOG_ERR("sample_once failed: %d", ret);
		} else {
			(void)sample_dispatcher_dispatch(&sample);
			activity_led_pulse();
		}

		health_monitor_feed(watchdog_channel);
        next += CONFIG_POWER_LOGGER_SAMPLE_PERIOD_MS;
        int64_t now = k_uptime_get();
        if (next <= now) next += ((now - next) / CONFIG_POWER_LOGGER_SAMPLE_PERIOD_MS + 1) * CONFIG_POWER_LOGGER_SAMPLE_PERIOD_MS;
        k_msleep((int32_t)(next - now));
	}
}

#endif

int main(void)
{
#if defined(CONFIG_GDL_POWER_SOURCE)
	static struct sampler_context sampler;
#endif
	int ret;

	LOG_INF("Generic Data Logger boot");
    ret = health_monitor_init();
    if (ret < 0) LOG_WRN("Progress monitor init failed: %d",ret);
#if defined(CONFIG_GDL_POWER_SOURCE)
	LOG_INF("sample_period_ms=%d fake_adc=%d real_adc=%d",
		CONFIG_POWER_LOGGER_SAMPLE_PERIOD_MS,
		IS_ENABLED(CONFIG_POWER_LOGGER_FAKE_ADC),
		IS_ENABLED(CONFIG_POWER_LOGGER_REAL_ADC));
#endif

/* Never confirm a trial image before health validation. Remote DFU is
 * intentionally disabled until the board's boot mode/slots are verified. */
#if IS_ENABLED(CONFIG_IMG_MANAGER)
    LOG_INF("Image confirmation managed externally; automatic confirmation disabled");
#endif

#if defined(CONFIG_GDL_POWER_SOURCE)
	ret = sampler_init(&sampler);
	if (ret < 0) {
		LOG_ERR("sampler_init failed: %d", ret);
		return 0;
	}

	if (IS_ENABLED(CONFIG_POWER_LOGGER_ENABLE_ZERO_CALIBRATION)) {
		LOG_INF("Keep motor/ESC idle: starting current zero calibration");
		ret = sampler_calibrate_current_zero(&sampler);
		if (ret < 0) {
			LOG_ERR("current zero calibration failed: %d", ret);
			return 0;
		}
	}

#endif

#if defined(CONFIG_GDL_MOTION_SOURCE)
	ret = motion_sampler_init();
	if (ret < 0) {
		LOG_ERR("motion_sampler_init failed: %d", ret);
		return 0;
	}
#endif
	ret = sample_dispatcher_init();
	if (ret < 0) {
		LOG_ERR("sample_dispatcher_init failed: %d", ret);
		return 0;
	}

#if IS_ENABLED(CONFIG_POWER_LOGGER_SD_CSV)
    (void)storage_sink_wait_startup();
#endif
	ret = activity_led_init();
	if (ret < 0) {
		LOG_WRN("activity_led_init failed: %d", ret);
	}

#if defined(CONFIG_GDL_POWER_SOURCE)
	k_thread_create(&sampler_thread_data, sampler_thread_stack,
			K_THREAD_STACK_SIZEOF(sampler_thread_stack),
			sampler_thread_entry, &sampler, NULL, NULL,
			SAMPLER_THREAD_PRIORITY, 0, K_NO_WAIT);
#endif
#if defined(CONFIG_GDL_MOTION_SOURCE)
	motion_sampler_start();
#endif

#if defined(CONFIG_POWER_LOGGER_WIFI_AP) && !defined(CONFIG_POWER_LOGGER_MQTT) && !defined(CONFIG_POWER_LOGGER_WEB_STATUS)
    ret = wifi_ap_start();
    if (ret < 0) LOG_ERR("Wi-Fi AP start failed: %d", ret);
#endif
	while (true) {
		k_sleep(K_FOREVER);
	}

	return 0;
}
