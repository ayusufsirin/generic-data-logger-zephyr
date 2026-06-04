#include "wifi_ap.h"

#include <errno.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/net/dhcpv4_server.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/net_mgmt.h>
#include <zephyr/net/wifi_mgmt.h>

LOG_MODULE_REGISTER(power_logger_wifi_ap, LOG_LEVEL_INF);

#if IS_ENABLED(CONFIG_POWER_LOGGER_WIFI_AP)

#define WIFI_AP_EVENT_MASK                                                      \
	(NET_EVENT_WIFI_AP_ENABLE_RESULT | NET_EVENT_WIFI_AP_DISABLE_RESULT |  \
	 NET_EVENT_WIFI_AP_STA_CONNECTED | NET_EVENT_WIFI_AP_STA_DISCONNECTED)

static struct net_if *wifi_ap_iface;
static struct net_mgmt_event_callback wifi_ap_cb;
K_MUTEX_DEFINE(wifi_ap_lock);
static bool wifi_ap_cb_registered;
static bool wifi_ap_started;

static void wifi_ap_event_handler(struct net_mgmt_event_callback *cb, uint64_t event,
				  struct net_if *iface)
{
	ARG_UNUSED(iface);

	switch (event) {
	case NET_EVENT_WIFI_AP_ENABLE_RESULT:
		LOG_INF("Wi-Fi AP enabled: %s", CONFIG_POWER_LOGGER_WIFI_AP_SSID);
		break;
	case NET_EVENT_WIFI_AP_DISABLE_RESULT:
		LOG_INF("Wi-Fi AP disabled");
		break;
	case NET_EVENT_WIFI_AP_STA_CONNECTED: {
		const struct wifi_ap_sta_info *sta_info = cb->info;

		LOG_INF("Wi-Fi station joined: %02X:%02X:%02X:%02X:%02X:%02X",
			sta_info->mac[0], sta_info->mac[1], sta_info->mac[2],
			sta_info->mac[3], sta_info->mac[4], sta_info->mac[5]);
		break;
	}
	case NET_EVENT_WIFI_AP_STA_DISCONNECTED: {
		const struct wifi_ap_sta_info *sta_info = cb->info;

		LOG_INF("Wi-Fi station left: %02X:%02X:%02X:%02X:%02X:%02X",
			sta_info->mac[0], sta_info->mac[1], sta_info->mac[2],
			sta_info->mac[3], sta_info->mac[4], sta_info->mac[5]);
		break;
	}
	default:
		break;
	}
}

static int wifi_ap_enable_dhcp_server(void)
{
	struct net_in_addr ap_addr;
#ifdef CONFIG_NET_DHCPV4_SERVER_OPTION_DNS_ADDRESS
	struct net_in_addr dns_addr;
#endif
	struct net_in_addr netmask;
	struct net_in_addr pool_start;

	if (net_addr_pton(AF_INET, CONFIG_POWER_LOGGER_WIFI_AP_IP_ADDRESS,
			  &ap_addr) != 0) {
		return -EINVAL;
	}

	if (net_addr_pton(AF_INET, CONFIG_POWER_LOGGER_WIFI_AP_NETMASK,
			  &netmask) != 0) {
		return -EINVAL;
	}

#ifdef CONFIG_NET_DHCPV4_SERVER_OPTION_DNS_ADDRESS
	if ((CONFIG_NET_DHCPV4_SERVER_OPTION_DNS_ADDRESS[0] != '\0') &&
	    (net_addr_pton(AF_INET, CONFIG_NET_DHCPV4_SERVER_OPTION_DNS_ADDRESS,
			   &dns_addr) == 0) &&
	    (memcmp(&ap_addr, &dns_addr, sizeof(ap_addr)) != 0)) {
		LOG_WRN("DHCP DNS %s differs from AP IP %s",
			CONFIG_NET_DHCPV4_SERVER_OPTION_DNS_ADDRESS,
			CONFIG_POWER_LOGGER_WIFI_AP_IP_ADDRESS);
	}
#endif

	net_if_ipv4_set_gw(wifi_ap_iface, &ap_addr);

	if (net_if_ipv4_addr_add(wifi_ap_iface, &ap_addr, NET_ADDR_MANUAL, 0) == NULL) {
		return -EIO;
	}

	if (!net_if_ipv4_set_netmask_by_addr(wifi_ap_iface, &ap_addr, &netmask)) {
		return -EIO;
	}

	pool_start = ap_addr;
	pool_start.s4_addr[3] = (uint8_t)(pool_start.s4_addr[3] + 10U);

	if (net_dhcpv4_server_start(wifi_ap_iface, &pool_start) != 0) {
		return -EIO;
	}

	LOG_INF("Wi-Fi AP DHCP server started at %d.%d.%d.%d",
		pool_start.s4_addr[0], pool_start.s4_addr[1],
		pool_start.s4_addr[2], pool_start.s4_addr[3]);
	return 0;
}

int wifi_ap_start(void)
{
	struct wifi_connect_req_params ap_config = { 0 };
	int ret;

	k_mutex_lock(&wifi_ap_lock, K_FOREVER);

	if (wifi_ap_started) {
		k_mutex_unlock(&wifi_ap_lock);
		return 0;
	}

	if (!wifi_ap_cb_registered) {
		net_mgmt_init_event_callback(&wifi_ap_cb, wifi_ap_event_handler,
					     WIFI_AP_EVENT_MASK);
		net_mgmt_add_event_callback(&wifi_ap_cb);
		wifi_ap_cb_registered = true;
	}

	wifi_ap_iface = net_if_get_wifi_sap();
	if (wifi_ap_iface == NULL) {
		k_mutex_unlock(&wifi_ap_lock);
		return -ENODEV;
	}

	ret = wifi_ap_enable_dhcp_server();
	if (ret < 0) {
		k_mutex_unlock(&wifi_ap_lock);
		return ret;
	}

	ap_config.ssid = (const uint8_t *)CONFIG_POWER_LOGGER_WIFI_AP_SSID;
	ap_config.ssid_length = strlen(CONFIG_POWER_LOGGER_WIFI_AP_SSID);
	ap_config.psk = (const uint8_t *)CONFIG_POWER_LOGGER_WIFI_AP_PSK;
	ap_config.psk_length = strlen(CONFIG_POWER_LOGGER_WIFI_AP_PSK);
	ap_config.channel = WIFI_CHANNEL_ANY;
	ap_config.band = WIFI_FREQ_BAND_2_4_GHZ;
	ap_config.security = (ap_config.psk_length == 0U) ?
		WIFI_SECURITY_TYPE_NONE : WIFI_SECURITY_TYPE_PSK;

	ret = net_mgmt(NET_REQUEST_WIFI_AP_ENABLE, wifi_ap_iface, &ap_config,
		       sizeof(ap_config));
	if (ret < 0) {
		k_mutex_unlock(&wifi_ap_lock);
		return ret;
	}

	wifi_ap_started = true;
	k_mutex_unlock(&wifi_ap_lock);
	return 0;
}

#else

int wifi_ap_start(void)
{
	return -ENOTSUP;
}

#endif
