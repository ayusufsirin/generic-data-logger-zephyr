#include "web_status.h"

#include "format_utils.h"
#include "wifi_ap.h"
#if defined(CONFIG_POWER_LOGGER_SD_CSV)
#include "storage_sink.h"
#endif

#include <errno.h>
#include <stdbool.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/net/socket.h>

LOG_MODULE_REGISTER(power_logger_web_status, LOG_LEVEL_INF);

#if IS_ENABLED(CONFIG_POWER_LOGGER_WEB_STATUS)

#define WEB_STATUS_THREAD_STACK_SIZE 4096
#define WEB_STATUS_THREAD_PRIORITY   6
#define WEB_STATUS_SD_STARTUP_WAIT_MS 2000

K_THREAD_STACK_DEFINE(web_status_thread_stack, WEB_STATUS_THREAD_STACK_SIZE);
static struct k_thread web_status_thread_data;
static struct k_mutex web_status_lock;
static bool web_status_started;
static bool web_status_have_sample;
static struct power_sample web_status_latest_sample;

#if defined(CONFIG_POWER_LOGGER_SD_CSV)
static void web_status_wait_for_storage_startup(void)
{
	int64_t deadline = k_uptime_get() + WEB_STATUS_SD_STARTUP_WAIT_MS;

	while (k_uptime_get() < deadline) {
		struct storage_sink_status status;

		if (storage_sink_get_status(&status) == 0) {
			if (status.ready || (status.last_error != 0)) {
				break;
			}
		}

		k_sleep(K_MSEC(100));
	}
}
#endif

static int web_status_send_all(int client_fd, const char *buf, size_t len)
{
	while (len > 0U) {
		ssize_t sent = zsock_send(client_fd, buf, len, 0);

		if (sent < 0) {
			return -errno;
		}

		buf += sent;
		len -= (size_t)sent;
	}

	return 0;
}

static int web_status_build_json(char *buf, size_t len)
{
	struct power_sample sample;
	bool have_sample;
	char voltage_v[24];
	char current_a[24];
	char power_w[24];
	char mah[24];
	char wh[24];

	k_mutex_lock(&web_status_lock, K_FOREVER);
	have_sample = web_status_have_sample;
	sample = web_status_latest_sample;
	k_mutex_unlock(&web_status_lock);

	if (!have_sample) {
		return snprintk(buf, len, "{\"ready\":false}\n");
	}

	format_float_3(voltage_v, sizeof(voltage_v), sample.voltage_v);
	format_float_3(current_a, sizeof(current_a), sample.current_a);
	format_float_3(power_w, sizeof(power_w), sample.power_w);
	format_float_3(mah, sizeof(mah), sample.mah);
	format_float_3(wh, sizeof(wh), sample.wh);

	return snprintk(buf, len,
			"{\"ready\":true,\"time_ms\":%llu,\"voltage_v\":%s,"
			"\"current_a\":%s,\"power_w\":%s,\"mah\":%s,\"wh\":%s,"
			"\"raw_current_mv\":%ld,\"raw_voltage_mv\":%ld}\n",
			sample.time_ms, voltage_v, current_a, power_w, mah, wh,
			(long)sample.raw_current_mv, (long)sample.raw_voltage_mv);
}

static int web_status_handle_client(int client_fd)
{
	static const char html_body[] =
		"<!DOCTYPE html><html><head><meta charset=\"utf-8\">"
		"<title>Generic Data Logger</title></head><body>"
		"<h1>Generic Data Logger</h1><pre id=\"status\">waiting...</pre>"
		"<script>"
		"async function update(){"
		"const r=await fetch('/status.json');"
		"document.getElementById('status').textContent=await r.text();"
		"}"
		"update();setInterval(update,1000);"
		"</script></body></html>\n";
	char request[256];
	char response[512];
	int ret;
	ssize_t received;
	bool wants_json = false;

	received = zsock_recv(client_fd, request, sizeof(request) - 1, 0);
	if (received < 0) {
		return -errno;
	}

	request[received] = '\0';
	if (strncmp(request, "GET /status.json", 16) == 0) {
		wants_json = true;
	}

	if (wants_json) {
		char body[256];
		int body_len = web_status_build_json(body, sizeof(body));

		if ((body_len <= 0) || ((size_t)body_len >= sizeof(body))) {
			return -ENOMEM;
		}

		ret = snprintk(response, sizeof(response),
			       "HTTP/1.1 200 OK\r\n"
			       "Content-Type: application/json\r\n"
			       "Connection: close\r\n"
			       "Content-Length: %d\r\n\r\n",
			       body_len);
		if ((ret <= 0) || ((size_t)ret >= sizeof(response))) {
			return -ENOMEM;
		}

		ret = web_status_send_all(client_fd, response, (size_t)ret);
		if (ret < 0) {
			return ret;
		}

		return web_status_send_all(client_fd, body, (size_t)body_len);
	}

	ret = snprintk(response, sizeof(response),
		       "HTTP/1.1 200 OK\r\n"
		       "Content-Type: text/html; charset=utf-8\r\n"
		       "Connection: close\r\n"
		       "Content-Length: %u\r\n\r\n",
		       (unsigned int)(sizeof(html_body) - 1U));
	if ((ret <= 0) || ((size_t)ret >= sizeof(response))) {
		return -ENOMEM;
	}

	ret = web_status_send_all(client_fd, response, (size_t)ret);
	if (ret < 0) {
		return ret;
	}

	return web_status_send_all(client_fd, html_body, sizeof(html_body) - 1U);
}

static void web_status_thread_entry(void *arg1, void *arg2, void *arg3)
{
	int server_fd = -1;

	ARG_UNUSED(arg1);
	ARG_UNUSED(arg2);
	ARG_UNUSED(arg3);

	while (true) {
		struct sockaddr_in addr = { 0 };
		int client_fd;
		int ret;
		int opt = 1;

#if defined(CONFIG_POWER_LOGGER_SD_CSV)
		web_status_wait_for_storage_startup();
#endif

		ret = wifi_ap_start();
		if (ret < 0) {
			LOG_WRN("Wi-Fi AP start failed: %d", ret);
			k_sleep(K_SECONDS(2));
			continue;
		}

		server_fd = zsock_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
		if (server_fd < 0) {
			LOG_ERR("HTTP socket create failed: %d", errno);
			k_sleep(K_SECONDS(2));
			continue;
		}

		(void)zsock_setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, &opt,
				       sizeof(opt));

		addr.sin_family = AF_INET;
		addr.sin_port = htons(CONFIG_POWER_LOGGER_WEB_STATUS_PORT);
		addr.sin_addr.s_addr = htonl(INADDR_ANY);

		ret = zsock_bind(server_fd, (struct sockaddr *)&addr, sizeof(addr));
		if (ret < 0) {
			LOG_ERR("HTTP bind failed: %d", errno);
			(void)zsock_close(server_fd);
			k_sleep(K_SECONDS(2));
			continue;
		}

		ret = zsock_listen(server_fd, 4);
		if (ret < 0) {
			LOG_ERR("HTTP listen failed: %d", errno);
			(void)zsock_close(server_fd);
			k_sleep(K_SECONDS(2));
			continue;
		}

		LOG_INF("Web status server listening on port %d",
			CONFIG_POWER_LOGGER_WEB_STATUS_PORT);

		while (true) {
			client_fd = zsock_accept(server_fd, NULL, NULL);
			if (client_fd < 0) {
				LOG_WRN("HTTP accept failed: %d", errno);
				break;
			}

			ret = web_status_handle_client(client_fd);
			if (ret < 0) {
				LOG_WRN("HTTP client handling failed: %d", ret);
			}

			(void)zsock_close(client_fd);
		}

		(void)zsock_close(server_fd);
		k_sleep(K_SECONDS(2));
	}
}

int web_status_init(void)
{
	k_mutex_init(&web_status_lock);

	if (!web_status_started) {
		k_thread_create(&web_status_thread_data, web_status_thread_stack,
				K_THREAD_STACK_SIZEOF(web_status_thread_stack),
				web_status_thread_entry, NULL, NULL, NULL,
				WEB_STATUS_THREAD_PRIORITY, 0, K_NO_WAIT);
		web_status_started = true;
	}

	return 0;
}

int web_status_update(const struct power_sample *sample)
{
	if (sample == NULL) {
		return -EINVAL;
	}

	k_mutex_lock(&web_status_lock, K_FOREVER);
	web_status_latest_sample = *sample;
	web_status_have_sample = true;
	k_mutex_unlock(&web_status_lock);

	return 0;
}

int web_status_flush(void)
{
	return 0;
}

#else

int web_status_init(void)
{
	return -ENOTSUP;
}

int web_status_update(const struct power_sample *sample)
{
	ARG_UNUSED(sample);
	return -ENOTSUP;
}

int web_status_flush(void)
{
	return -ENOTSUP;
}

#endif
