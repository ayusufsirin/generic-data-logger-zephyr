#include "uart_sink.h"

#include "format_utils.h"

#include <errno.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(power_logger_uart_sink, LOG_LEVEL_INF);

#if IS_ENABLED(CONFIG_POWER_LOGGER_UART_SINK)

#define UART_SINK_THREAD_STACK_SIZE 3072
#define UART_SINK_THREAD_PRIORITY   6

K_MSGQ_DEFINE(uart_sink_queue, sizeof(struct power_sample),
	      CONFIG_POWER_LOGGER_UART_QUEUE_DEPTH, 4);
K_THREAD_STACK_DEFINE(uart_sink_thread_stack, UART_SINK_THREAD_STACK_SIZE);
static struct k_thread uart_sink_thread_data;
static bool uart_sink_started;
static uint32_t uart_sink_drop_count;

static void uart_sink_thread_entry(void *arg1, void *arg2, void *arg3)
{
	struct power_sample sample;

	ARG_UNUSED(arg1);
	ARG_UNUSED(arg2);
	ARG_UNUSED(arg3);

	while (true) {
		char v[24];
		char i[24];
		char p[24];
		char mah[24];
		char wh[24];

		(void)k_msgq_get(&uart_sink_queue, &sample, K_FOREVER);

		format_float_3(v, sizeof(v), sample.voltage_v);
		format_float_3(i, sizeof(i), sample.current_a);
		format_float_3(p, sizeof(p), sample.power_w);
		format_float_3(mah, sizeof(mah), sample.mah);
		format_float_3(wh, sizeof(wh), sample.wh);

		LOG_INF("t=%llu ms V=%s V I=%s A P=%s W mAh=%s Wh=%s raw_i=%ld mV raw_v=%ld mV",
			sample.time_ms, v, i, p, mah, wh,
			(long)sample.raw_current_mv, (long)sample.raw_voltage_mv);

		if (uart_sink_drop_count > 0U) {
			LOG_WRN("UART queue drops: %lu", (unsigned long)uart_sink_drop_count);
			uart_sink_drop_count = 0U;
		}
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

	LOG_INF("UART sink enabled");
	return 0;
}

int uart_sink_write(const struct power_sample *sample)
{
	int ret;

	if (sample == NULL) {
		return -EINVAL;
	}

	ret = k_msgq_put(&uart_sink_queue, sample, K_NO_WAIT);
	if (ret < 0) {
		uart_sink_drop_count++;
	}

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
