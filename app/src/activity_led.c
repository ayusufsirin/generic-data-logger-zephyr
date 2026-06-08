#include "activity_led.h"

#include <errno.h>
#include <stdbool.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/util.h>

LOG_MODULE_REGISTER(power_logger_activity_led, LOG_LEVEL_INF);

#define ACTIVITY_LED_NODE DT_ALIAS(led0)

#if IS_ENABLED(CONFIG_POWER_LOGGER_ACTIVITY_LED) && DT_NODE_HAS_STATUS(ACTIVITY_LED_NODE, okay)

static const struct gpio_dt_spec activity_led = GPIO_DT_SPEC_GET(ACTIVITY_LED_NODE, gpios);
static struct k_work_delayable activity_led_off_work;
static bool activity_led_ready;

static void activity_led_off_handler(struct k_work *work)
{
	ARG_UNUSED(work);

	if (!activity_led_ready) {
		return;
	}

	(void)gpio_pin_set_dt(&activity_led, 0);
}

int activity_led_init(void)
{
	int ret;

	if (!device_is_ready(activity_led.port)) {
		LOG_WRN("Activity LED device is not ready");
		return -ENODEV;
	}

	ret = gpio_pin_configure_dt(&activity_led, GPIO_OUTPUT_INACTIVE);
	if (ret < 0) {
		LOG_ERR("gpio_pin_configure_dt(activity_led) failed: %d", ret);
		return ret;
	}

	k_work_init_delayable(&activity_led_off_work, activity_led_off_handler);
	activity_led_ready = true;

	LOG_INF("Activity LED enabled");
	return 0;
}

void activity_led_pulse(void)
{
	if (!activity_led_ready) {
		return;
	}

	(void)gpio_pin_set_dt(&activity_led, 1);
	(void)k_work_reschedule(&activity_led_off_work,
				K_MSEC(MIN(CONFIG_POWER_LOGGER_ACTIVITY_LED_PULSE_MS,
					   CONFIG_POWER_LOGGER_SAMPLE_PERIOD_MS)));
}

#else

int activity_led_init(void)
{
	if (IS_ENABLED(CONFIG_POWER_LOGGER_ACTIVITY_LED)) {
		LOG_INF("Activity LED requested, but no led0 alias is available");
	}

	return 0;
}

void activity_led_pulse(void)
{
}

#endif
