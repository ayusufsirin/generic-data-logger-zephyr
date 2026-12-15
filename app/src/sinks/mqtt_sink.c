#include "mqtt_sink.h"

#include "format_utils.h"
#include "measurement_record.h"
#include "sample_dispatcher.h"
#include "wifi_ap.h"
#if defined(CONFIG_POWER_LOGGER_SD_CSV)
#include "storage_sink.h"
#endif

#include <errno.h>
#include <stdbool.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/net/mqtt.h>
#include <zephyr/net/socket.h>

LOG_MODULE_REGISTER(power_logger_mqtt_sink, LOG_LEVEL_INF);

#if IS_ENABLED(CONFIG_POWER_LOGGER_MQTT)

#define MQTT_THREAD_STACK_SIZE      4608
#define MQTT_THREAD_PRIORITY        6
#define MQTT_CONNECT_TIMEOUT_MS 5000
#define MQTT_POLL_INTERVAL_MS    250
#define MQTT_SD_STARTUP_WAIT_MS  2000

K_MSGQ_DEFINE(mqtt_sink_queue, sizeof(struct measurement_record),
	      CONFIG_POWER_LOGGER_MQTT_QUEUE_DEPTH, 4);
K_THREAD_STACK_DEFINE(mqtt_sink_thread_stack, MQTT_THREAD_STACK_SIZE);
static struct k_thread mqtt_sink_thread_data;
static bool mqtt_sink_started;
static atomic_t mqtt_sink_drop_count;
static atomic_t mqtt_sink_publish_count;

static struct mqtt_client mqtt_client_ctx;
static struct sockaddr_storage mqtt_broker;
static struct zsock_pollfd mqtt_fds[1];
static uint8_t mqtt_rx_buffer[512];
#if defined(CONFIG_GDL_MOTION_SOURCE)
static uint8_t mqtt_tx_buffer[MOTION_JSON_MAX + 256];
#else
static uint8_t mqtt_tx_buffer[512];
#endif
static atomic_t mqtt_connected;
static uint16_t mqtt_message_id = 1U;
static atomic_t mqtt_sink_last_error;

static void mqtt_prepare_fds(void)
{
	mqtt_fds[0].fd = mqtt_client_ctx.transport.tcp.sock;
	mqtt_fds[0].events = ZSOCK_POLLIN;
	mqtt_fds[0].revents = 0;
}

static void mqtt_event_handler(struct mqtt_client *const client,
			       const struct mqtt_evt *evt)
{
	ARG_UNUSED(client);

	switch (evt->type) {
	case MQTT_EVT_CONNACK:
		if (evt->result == 0) {
			atomic_set(&mqtt_connected, 1);
			atomic_set(&mqtt_sink_last_error, 0);
			LOG_INF("MQTT connected: %s:%d topic=%s",
				CONFIG_POWER_LOGGER_MQTT_BROKER_IPV4,
				CONFIG_POWER_LOGGER_MQTT_BROKER_PORT,
				CONFIG_POWER_LOGGER_MQTT_TOPIC);
		} else {
			LOG_ERR("MQTT CONNACK failed: %d", evt->result);
		}
		break;
	case MQTT_EVT_DISCONNECT:
		LOG_WRN("MQTT disconnected: %d", evt->result);
		atomic_clear(&mqtt_connected);
		break;
	default:
		break;
	}
}

static void mqtt_disconnect_internal(void)
{
	if (atomic_get(&mqtt_connected)) {
		(void)mqtt_disconnect(&mqtt_client_ctx, NULL);
	} else if (mqtt_client_ctx.transport.tcp.sock >= 0) {
		(void)mqtt_abort(&mqtt_client_ctx);
	}

	atomic_clear(&mqtt_connected);
	mqtt_client_ctx.transport.tcp.sock = -1;
}

static int mqtt_wait_for_connack(void)
{
	int64_t deadline = k_uptime_get() + MQTT_CONNECT_TIMEOUT_MS;

	while (!atomic_get(&mqtt_connected) && (k_uptime_get() < deadline)) {
		int timeout_ms = (int)(deadline - k_uptime_get());
		int ret;

		if (timeout_ms < 0) {
			timeout_ms = 0;
		}

		ret = zsock_poll(mqtt_fds, ARRAY_SIZE(mqtt_fds), timeout_ms);
		if (ret < 0) {
			return -errno;
		}

		if (ret == 0) {
			continue;
		}

		if ((mqtt_fds[0].revents & ZSOCK_POLLIN) != 0) {
			ret = mqtt_input(&mqtt_client_ctx);
			if (ret != 0) {
				return ret;
			}
		}

		if ((mqtt_fds[0].revents &
		     (ZSOCK_POLLERR | ZSOCK_POLLHUP | ZSOCK_POLLNVAL)) != 0) {
			return -ENOTCONN;
		}
	}

	return atomic_get(&mqtt_connected) ? 0 : -ETIMEDOUT;
}

static int mqtt_connect_broker(void)
{
	struct sockaddr_in *broker4 = (struct sockaddr_in *)&mqtt_broker;
	int ret;

	memset(&mqtt_client_ctx, 0, sizeof(mqtt_client_ctx));
	memset(&mqtt_broker, 0, sizeof(mqtt_broker));
	atomic_clear(&mqtt_connected);
	mqtt_client_ctx.transport.tcp.sock = -1;

	broker4->sin_family = AF_INET;
	broker4->sin_port = htons(CONFIG_POWER_LOGGER_MQTT_BROKER_PORT);
	ret = zsock_inet_pton(AF_INET, CONFIG_POWER_LOGGER_MQTT_BROKER_IPV4,
			      &broker4->sin_addr);
	if (ret != 1) {
		return -EINVAL;
	}

	mqtt_client_init(&mqtt_client_ctx);
    mqtt_client_ctx.transport.tcp.sock = -1;
	mqtt_client_ctx.broker = &mqtt_broker;
	mqtt_client_ctx.evt_cb = mqtt_event_handler;
	mqtt_client_ctx.client_id.utf8 = (uint8_t *)CONFIG_POWER_LOGGER_MQTT_CLIENT_ID;
	mqtt_client_ctx.client_id.size = strlen(CONFIG_POWER_LOGGER_MQTT_CLIENT_ID);
	mqtt_client_ctx.protocol_version = MQTT_VERSION_3_1_1;
	mqtt_client_ctx.rx_buf = mqtt_rx_buffer;
	mqtt_client_ctx.rx_buf_size = sizeof(mqtt_rx_buffer);
	mqtt_client_ctx.tx_buf = mqtt_tx_buffer;
	mqtt_client_ctx.tx_buf_size = sizeof(mqtt_tx_buffer);
	mqtt_client_ctx.transport.type = MQTT_TRANSPORT_NON_SECURE;
	mqtt_client_ctx.keepalive = CONFIG_POWER_LOGGER_MQTT_KEEPALIVE_SEC;

	ret = mqtt_connect(&mqtt_client_ctx);
    if (ret != 0) {
        mqtt_client_ctx.transport.tcp.sock = -1; /* upstream handles failure cleanup */
        return ret;
    }

    mqtt_prepare_fds();
	ret = mqtt_wait_for_connack();
	if (ret < 0) {
		mqtt_disconnect_internal();
	}

	return ret;
}

static int mqtt_process_once(int timeout_ms)
{
	int keepalive_ms;
	int poll_timeout;
	int ret;

	if (!atomic_get(&mqtt_connected)) {
		return -ENOTCONN;
	}

	keepalive_ms = (int)mqtt_keepalive_time_left(&mqtt_client_ctx);
	poll_timeout = timeout_ms;
	if ((keepalive_ms >= 0) &&
	    ((poll_timeout < 0) || (keepalive_ms < poll_timeout))) {
		poll_timeout = keepalive_ms;
	}

	ret = zsock_poll(mqtt_fds, ARRAY_SIZE(mqtt_fds), poll_timeout);
	if (ret < 0) {
		return -errno;
	}

	if (ret == 0) {
		ret = mqtt_live(&mqtt_client_ctx);
		return (ret == -EAGAIN) ? 0 : ret;
	}

	if ((mqtt_fds[0].revents & ZSOCK_POLLIN) != 0) {
		ret = mqtt_input(&mqtt_client_ctx);
		if (ret != 0) {
			return ret;
		}
	}

	if ((mqtt_fds[0].revents &
	     (ZSOCK_POLLERR | ZSOCK_POLLHUP | ZSOCK_POLLNVAL)) != 0) {
		return -ENOTCONN;
	}

	return 0;
}

static int mqtt_publish_record(const struct measurement_record *record)
{
    const struct power_sample *sample = &record->data.power;
	char voltage_v[24];
	char current_a[24];
	char power_w[24];
	char mah[24];
	char wh[24];
	#if defined(CONFIG_GDL_MOTION_SOURCE)
    char payload[MOTION_JSON_MAX];
#else
    char payload[256];
#endif
	struct mqtt_publish_param param = { 0 };
	struct mqtt_topic topic = {
		.topic = {
			.utf8 = (uint8_t *)CONFIG_POWER_LOGGER_MQTT_TOPIC,
			.size = strlen(CONFIG_POWER_LOGGER_MQTT_TOPIC),
		},
		.qos = MQTT_QOS_0_AT_MOST_ONCE,
	};
	int len;
	int ret;

#if defined(CONFIG_GDL_MOTION_SOURCE)
    if (record->kind == MEASUREMENT_MOTION) {
        topic.topic.utf8 = (uint8_t *)CONFIG_GDL_MOTION_MQTT_TOPIC;
        topic.topic.size = strlen(CONFIG_GDL_MOTION_MQTT_TOPIC);
        len = motion_format_json(payload, sizeof(payload), &record->data.motion);
    } else
#endif
    {
	format_float_3(voltage_v, sizeof(voltage_v), sample->voltage_v);
	format_float_3(current_a, sizeof(current_a), sample->current_a);
	format_float_3(power_w, sizeof(power_w), sample->power_w);
	format_float_3(mah, sizeof(mah), sample->mah);
	format_float_3(wh, sizeof(wh), sample->wh);

	len = snprintk(payload, sizeof(payload),
		       "{\"time_ms\":%llu,\"voltage_v\":%s,\"current_a\":%s,"
		       "\"power_w\":%s,\"mah\":%s,\"wh\":%s,"
		       "\"raw_current_mv\":%ld,\"raw_voltage_mv\":%ld}",
		       sample->time_ms, voltage_v, current_a, power_w, mah, wh,
		       (long)sample->raw_current_mv, (long)sample->raw_voltage_mv);
    }

	if ((len <= 0) || ((size_t)len >= sizeof(payload))) {
		return -ENOMEM;
	}

	param.message.topic = topic;
	param.message.payload.data = payload;
	param.message.payload.len = len;
	param.message_id = mqtt_message_id++;
	param.dup_flag = 0U;
	param.retain_flag = 0U;

	ret = mqtt_publish(&mqtt_client_ctx, &param);
	if (ret != 0) {
		return ret;
	}

	atomic_inc(&mqtt_sink_publish_count);
	#if CONFIG_POWER_LOGGER_MQTT_PROGRESS_EVERY_N_SAMPLES > 0
    if (
	    ((atomic_get(&mqtt_sink_publish_count) %
	      CONFIG_POWER_LOGGER_MQTT_PROGRESS_EVERY_N_SAMPLES) == 0U)) {
		LOG_INF("MQTT samples published: %lu",
			(unsigned long)atomic_get(&mqtt_sink_publish_count));

		if (atomic_get(&mqtt_sink_drop_count) > 0) {
			LOG_WRN("MQTT queue drops: %lu",
				(unsigned long)atomic_get(&mqtt_sink_drop_count));
		}
	}

#endif
	return 0;
}

static void mqtt_sink_thread_entry(void *arg1, void *arg2, void *arg3)
{
	struct measurement_record sample;

	ARG_UNUSED(arg1);
	ARG_UNUSED(arg2);
	ARG_UNUSED(arg3);

	while (true) {
		int ret;

		if (atomic_get(&power_logger_sinks_suspended)) {
			while (k_msgq_get(&mqtt_sink_queue, &sample, K_NO_WAIT) == 0) atomic_inc(&mqtt_sink_drop_count);
			if (atomic_get(&mqtt_connected)) {
				mqtt_disconnect(&mqtt_client_ctx, NULL);
				atomic_clear(&mqtt_connected);
			}
			k_sleep(K_MSEC(100));
			continue;
		}


			ret = wifi_ap_start();
			if (ret < 0) {
				atomic_set(&mqtt_sink_last_error, ret);
				LOG_WRN("Wi-Fi AP start failed: %d", ret);
				k_sleep(K_MSEC(CONFIG_POWER_LOGGER_MQTT_RETRY_DELAY_MS));
				continue;
			}

			ret = mqtt_connect_broker();
			if (ret < 0) {
				atomic_set(&mqtt_sink_last_error, ret);
				LOG_WRN("MQTT connect failed: %d", ret);
				k_sleep(K_MSEC(CONFIG_POWER_LOGGER_MQTT_RETRY_DELAY_MS));
				continue;
		}

	while (atomic_get(&mqtt_connected)) {
			if (atomic_get(&power_logger_sinks_suspended)) {
				break;
			}

			ret = k_msgq_get(&mqtt_sink_queue, &sample, K_NO_WAIT);
			if (ret == 0) {
				ret = mqtt_publish_record(&sample);
				if (ret < 0) {
					atomic_set(&mqtt_sink_last_error, ret);
					atomic_inc(&mqtt_sink_drop_count);
                    LOG_WRN("MQTT publish failed: %d", ret);
					break;
				}

				/* Keep the connection serviced without stalling after each publish. */
				ret = mqtt_process_once(0);
				if (ret < 0) {
					atomic_set(&mqtt_sink_last_error, ret);
					LOG_WRN("MQTT connection lost: %d", ret);
					break;
				}

				continue;
			} else if (ret != -EAGAIN) {
				continue;
			}

			ret = mqtt_process_once(MQTT_POLL_INTERVAL_MS);
			if (ret < 0) {
				atomic_set(&mqtt_sink_last_error, ret);
				LOG_WRN("MQTT connection lost: %d", ret);
				break;
			}
		}

		mqtt_disconnect_internal();
		k_sleep(K_MSEC(CONFIG_POWER_LOGGER_MQTT_RETRY_DELAY_MS));
	}
}

int mqtt_sink_init(void)
{
	if (!mqtt_sink_started) {
		k_thread_create(&mqtt_sink_thread_data, mqtt_sink_thread_stack,
				K_THREAD_STACK_SIZEOF(mqtt_sink_thread_stack),
				mqtt_sink_thread_entry, NULL, NULL, NULL,
				MQTT_THREAD_PRIORITY, 0, K_NO_WAIT);
		mqtt_sink_started = true;
	}

	return 0;
}

static int mqtt_enqueue(const struct measurement_record *record)
{
    if (atomic_get(&power_logger_sinks_suspended)) { atomic_inc(&mqtt_sink_drop_count); return -EBUSY; }
    int ret = k_msgq_put(&mqtt_sink_queue, record, K_NO_WAIT);
    if (ret < 0) atomic_inc(&mqtt_sink_drop_count);
    return ret;
}
int mqtt_sink_write(const struct power_sample *sample)
{
    if (!sample) return -EINVAL;
    struct measurement_record record = { .kind = MEASUREMENT_POWER, .data.power = *sample };
    return mqtt_enqueue(&record);
}
#if defined(CONFIG_GDL_MOTION_SOURCE)
int mqtt_sink_write_motion(const struct motion_sample *sample)
{
    if (!sample) return -EINVAL;
    struct measurement_record record = { .kind = MEASUREMENT_MOTION, .data.motion = *sample };
    return mqtt_enqueue(&record);
}
#endif

int mqtt_sink_flush(void)
{
	return 0;
}

int mqtt_sink_get_status(struct mqtt_sink_status *status)
{
	if (status == NULL) {
		return -EINVAL;
	}

	status->connected = atomic_get(&mqtt_connected);
	status->published_samples = atomic_get(&mqtt_sink_publish_count);
	status->queue_drops = (uint32_t)atomic_get(&mqtt_sink_drop_count);
	status->last_error = atomic_get(&mqtt_sink_last_error);
	return 0;
}

#else

int mqtt_sink_init(void)
{
	return -ENOTSUP;
}

int mqtt_sink_write(const struct power_sample *sample)
{
	ARG_UNUSED(sample);
	return -ENOTSUP;
}

int mqtt_sink_flush(void)
{
	return -ENOTSUP;
}

int mqtt_sink_get_status(struct mqtt_sink_status *status)
{
	ARG_UNUSED(status);
	return -ENOTSUP;
}

#endif
