#include "uart_sink.h"

#include "format_utils.h"
#include "mqtt_sink.h"
#include "storage_sink.h"

#include <errno.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(power_logger_uart_sink, LOG_LEVEL_INF);

#if IS_ENABLED(CONFIG_POWER_LOGGER_UART_SINK)

#define UART_SINK_THREAD_STACK_SIZE 2048
#define UART_SINK_THREAD_PRIORITY   6

K_THREAD_STACK_DEFINE(uart_sink_thread_stack, UART_SINK_THREAD_STACK_SIZE);
static struct k_thread uart_sink_thread_data;
static bool uart_sink_started;
static bool uart_sink_have_sample;
static struct power_sample uart_sink_latest_sample;
static uint32_t uart_sink_sample_count;
static struct k_spinlock snapshot_lock;

static void uart_sink_thread_entry(void *arg1, void *arg2, void *arg3)
{
	ARG_UNUSED(arg1);
	ARG_UNUSED(arg2);
	ARG_UNUSED(arg3);

	while (true) {
		struct storage_sink_status storage_status = { 0 };
		struct mqtt_sink_status mqtt_status = { 0 };

		k_msleep(CONFIG_POWER_LOGGER_UART_STATUS_PERIOD_MS);

#if IS_ENABLED(CONFIG_POWER_LOGGER_SD_CSV)
		(void)storage_sink_get_status(&storage_status);
#endif

#if IS_ENABLED(CONFIG_POWER_LOGGER_MQTT)
		(void)mqtt_sink_get_status(&mqtt_status);
#endif

		struct power_sample sample;
		k_spinlock_key_t key = k_spin_lock(&snapshot_lock);
		bool have_sample = uart_sink_have_sample;
		sample = uart_sink_latest_sample;
		uint32_t sample_count = uart_sink_sample_count;
		k_spin_unlock(&snapshot_lock, key);

		if (!have_sample) {
			LOG_INF("status: waiting for first sample sd=%s written=%lu sd_err=%d mqtt=%s published=%lu mqtt_err=%d",
				storage_status.ready ? "ready" : "down",
				(unsigned long)storage_status.samples_written,
				storage_status.last_error,
				mqtt_status.connected ? "up" : "down",
				(unsigned long)mqtt_status.published_samples,
				mqtt_status.last_error);
			continue;
		}

		char voltage_v[24];
		char current_a[24];
		char power_w[24];

		format_float_3(voltage_v, sizeof(voltage_v), sample.voltage_v);
		format_float_3(current_a, sizeof(current_a), sample.current_a);
		format_float_3(power_w, sizeof(power_w), sample.power_w);

		LOG_INF("status: samples=%lu last_t=%llu V=%s I=%s P=%s raw_i=%ld raw_v=%ld sd=%s written=%lu sd_drops=%lu sd_err=%d mqtt=%s published=%lu mqtt_drops=%lu mqtt_err=%d",
			(unsigned long)sample_count,
			sample.time_ms,
			voltage_v,
			current_a,
			power_w,
			(long)sample.raw_current_mv,
			(long)sample.raw_voltage_mv,
			storage_status.ready ? "ready" : "down",
			(unsigned long)storage_status.samples_written,
			(unsigned long)storage_status.queue_drops,
			storage_status.last_error,
			mqtt_status.connected ? "up" : "down",
			(unsigned long)mqtt_status.published_samples,
			(unsigned long)mqtt_status.queue_drops,
			mqtt_status.last_error);
	}
}

int uart_sink_init(void)
{
	if (!uart_sink_started) {
		k_thread_create(&uart_sink_thread_data, uart_sink_thread_stack,
				K_THREAD_STACK_SIZEOF(uart_sink_thread_stack),
				uart_sink_thread_entry, NULL, NULL, NULL,
				UART_SINK_THREAD_PRIORITY, 0, K_NO_WAIT);
		uart_sink_started = true;
	}

	LOG_INF("UART status sink enabled");
	return 0;
}

int uart_sink_write(const struct power_sample *sample)
{
	if (sample == NULL) {
		return -EINVAL;
	}

	k_spinlock_key_t key = k_spin_lock(&snapshot_lock);
	uart_sink_latest_sample = *sample;
	uart_sink_have_sample = true;
	uart_sink_sample_count++;
	k_spin_unlock(&snapshot_lock, key);
	return 0;
}

int uart_sink_flush(void)
{
	return 0;
}

#else

int uart_sink_init(void)
{
	return -ENOTSUP;
}

int uart_sink_write(const struct power_sample *sample)
{
	ARG_UNUSED(sample);
	return -ENOTSUP;
}

int uart_sink_flush(void)
{
	return -ENOTSUP;
}

#endif
