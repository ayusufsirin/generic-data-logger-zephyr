#include "captive_dns.h"

#include "wifi_ap.h"

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/net/net_ip.h>
#include <zephyr/net/socket.h>

LOG_MODULE_REGISTER(power_logger_captive_dns, LOG_LEVEL_INF);

#if IS_ENABLED(CONFIG_POWER_LOGGER_WEB_STATUS_CAPTIVE_DNS)

#define DNS_THREAD_STACK_SIZE 3072
#define DNS_THREAD_PRIORITY   6
#define DNS_PORT              53
#define DNS_RETRY_DELAY_MS    2000

K_THREAD_STACK_DEFINE(captive_dns_thread_stack, DNS_THREAD_STACK_SIZE);
static struct k_thread captive_dns_thread_data;
static bool captive_dns_started;

static uint16_t dns_read_u16(const uint8_t *buf)
{
	return ((uint16_t)buf[0] << 8) | buf[1];
}

static void dns_write_u16(uint8_t *buf, uint16_t value)
{
	buf[0] = (uint8_t)(value >> 8);
	buf[1] = (uint8_t)(value & 0xffU);
}

static void dns_write_u32(uint8_t *buf, uint32_t value)
{
	buf[0] = (uint8_t)(value >> 24);
	buf[1] = (uint8_t)((value >> 16) & 0xffU);
	buf[2] = (uint8_t)((value >> 8) & 0xffU);
	buf[3] = (uint8_t)(value & 0xffU);
}

static int captive_dns_build_reply(const uint8_t *request, size_t request_len,
				   uint8_t *reply, size_t reply_len,
				   const struct net_in_addr *ap_addr)
{
	size_t offset = 12U;
	size_t qname_end;
	uint16_t flags;
	uint16_t qtype;
	uint16_t qclass;
	bool answer_a = false;

	if ((request_len < 17U) || (reply_len < 32U)) {
		return -EINVAL;
	}

	if ((request[2] & 0x80U) != 0U) {
		return -EINVAL;
	}

	if (dns_read_u16(&request[4]) == 0U) {
		return -EINVAL;
	}

	while (offset < request_len) {
		uint8_t label_len = request[offset++];

		if (label_len == 0U) {
			break;
		}

		if ((label_len & 0xC0U) != 0U) {
			return -EINVAL;
		}

		offset += label_len;
		if (offset >= request_len) {
			return -EINVAL;
		}
	}

	qname_end = offset;
	if ((qname_end + 4U) > request_len) {
		return -EINVAL;
	}

	qtype = dns_read_u16(&request[qname_end]);
	qclass = dns_read_u16(&request[qname_end + 2U]);
	answer_a = ((qtype == 1U) || (qtype == 255U)) && (qclass == 1U);

	memcpy(reply, request, qname_end + 4U);

	flags = 0x8000U | 0x0080U | (dns_read_u16(&request[2]) & 0x0100U);
	dns_write_u16(&reply[2], flags);
	dns_write_u16(&reply[4], 1U);
	dns_write_u16(&reply[6], answer_a ? 1U : 0U);
	dns_write_u16(&reply[8], 0U);
	dns_write_u16(&reply[10], 0U);

	if (!answer_a) {
		return (int)(qname_end + 4U);
	}

	offset = qname_end + 4U;
	if ((offset + 16U) > reply_len) {
		return -ENOMEM;
	}

	reply[offset++] = 0xC0U;
	reply[offset++] = 0x0CU;
	dns_write_u16(&reply[offset], 1U);
	offset += 2U;
	dns_write_u16(&reply[offset], 1U);
	offset += 2U;
	dns_write_u32(&reply[offset], 60U);
	offset += 4U;
	dns_write_u16(&reply[offset], 4U);
	offset += 2U;
	memcpy(&reply[offset], ap_addr->s4_addr, sizeof(ap_addr->s4_addr));
	offset += sizeof(ap_addr->s4_addr);

	return (int)offset;
}

static void captive_dns_thread_entry(void *arg1, void *arg2, void *arg3)
{
	struct net_in_addr ap_addr;
	int server_fd = -1;

	ARG_UNUSED(arg1);
	ARG_UNUSED(arg2);
	ARG_UNUSED(arg3);

	if (net_addr_pton(AF_INET, CONFIG_POWER_LOGGER_WIFI_AP_IP_ADDRESS, &ap_addr) != 0) {
		LOG_ERR("Invalid AP IP for captive DNS: %s",
			CONFIG_POWER_LOGGER_WIFI_AP_IP_ADDRESS);
		return;
	}

	while (true) {
		struct sockaddr_in addr = { 0 };
		int ret;

		ret = wifi_ap_start();
		if (ret < 0) {
			LOG_WRN("Wi-Fi AP start failed before DNS: %d", ret);
			k_sleep(K_MSEC(DNS_RETRY_DELAY_MS));
			continue;
		}

		server_fd = zsock_socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
		if (server_fd < 0) {
			LOG_ERR("DNS socket create failed: %d", errno);
			k_sleep(K_MSEC(DNS_RETRY_DELAY_MS));
			continue;
		}

		addr.sin_family = AF_INET;
		addr.sin_port = htons(DNS_PORT);
		addr.sin_addr.s_addr = htonl(INADDR_ANY);

		ret = zsock_bind(server_fd, (struct sockaddr *)&addr, sizeof(addr));
		if (ret < 0) {
			LOG_ERR("DNS bind failed: %d", errno);
			(void)zsock_close(server_fd);
			k_sleep(K_MSEC(DNS_RETRY_DELAY_MS));
			continue;
		}

		LOG_INF("Captive DNS responder listening on port %d", DNS_PORT);

		while (true) {
			uint8_t request[512];
			uint8_t reply[512];
			struct sockaddr_in client_addr;
			socklen_t client_len = sizeof(client_addr);
			ssize_t received;
			int reply_len;

			received = zsock_recvfrom(server_fd, request, sizeof(request), 0,
						  (struct sockaddr *)&client_addr,
						  &client_len);
			if (received < 0) {
				LOG_WRN("DNS recvfrom failed: %d", errno);
				break;
			}

			reply_len = captive_dns_build_reply(request, (size_t)received,
							      reply, sizeof(reply), &ap_addr);
			if (reply_len < 0) {
				continue;
			}

			(void)zsock_sendto(server_fd, reply, (size_t)reply_len, 0,
					   (struct sockaddr *)&client_addr, client_len);
		}

		(void)zsock_close(server_fd);
		k_sleep(K_MSEC(DNS_RETRY_DELAY_MS));
	}
}

int captive_dns_init(void)
{
	if (!captive_dns_started) {
		k_thread_create(&captive_dns_thread_data, captive_dns_thread_stack,
				K_THREAD_STACK_SIZEOF(captive_dns_thread_stack),
				captive_dns_thread_entry, NULL, NULL, NULL,
				DNS_THREAD_PRIORITY, 0, K_NO_WAIT);
		captive_dns_started = true;
	}

	return 0;
}

#else

int captive_dns_init(void)
{
	return -ENOTSUP;
}

#endif
