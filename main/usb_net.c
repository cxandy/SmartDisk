/* USB NCM to lwIP bridge with a DHCP server.
 *
 * The USB class side is handled by esp_tinyusb's NCM driver. This file exposes
 * it as a normal Ethernet netif, following the ESP-IDF sta2eth example
 * (Unlicense OR CC0-1.0).
 */
#include "usb_net.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dhcpserver/dhcpserver_options.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "lwip/esp_netif_net_stack.h"
#include "tinyusb_net.h"

static const char *TAG = "usb_net";

static esp_netif_t *s_netif;

/* Keep this off the Wi-Fi AP subnet (192.168.4.0/24). */
static esp_netif_ip_info_t s_ip = {
    .ip = { .addr = ESP_IP4TOADDR(192, 168, 7, 1) },
    .gw = { .addr = ESP_IP4TOADDR(192, 168, 7, 1) },
    .netmask = { .addr = ESP_IP4TOADDR(255, 255, 255, 0) },
};

/* Derive the USB-side address: locally administered, unicast, based on the
 * factory Wi-Fi station MAC so it is stable per device. */
static esp_err_t usb_mac(uint8_t mac[6])
{
    ESP_RETURN_ON_ERROR(esp_read_mac(mac, ESP_MAC_WIFI_STA), TAG, "read MAC failed");
    mac[0] = (mac[0] & 0xFC) | 0x02;
    return ESP_OK;
}

void usb_net_mac_string(char out[18])
{
    uint8_t mac[6];
    if (usb_mac(mac) != ESP_OK) {
        memcpy(out, "020000000000", 13);
        return;
    }
    snprintf(out, 18, "%02X%02X%02X%02X%02X%02X",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

static void l2_free(void *handle, void *buffer)
{
    (void)handle;
    free(buffer);
}

static esp_err_t netif_transmit(void *handle, void *buffer, size_t len)
{
    (void)handle;
    esp_err_t err = tinyusb_net_send_sync(buffer, len, NULL, pdMS_TO_TICKS(100));
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "NCM transmit failed: %s", esp_err_to_name(err));
    }
    return err;
}

static esp_err_t netif_receive(void *buffer, uint16_t len, void *ctx)
{
    (void)ctx;
    if (!s_netif) {
        return ESP_ERR_INVALID_STATE;
    }
    void *copy = malloc(len);
    if (!copy) {
        return ESP_ERR_NO_MEM;
    }
    memcpy(copy, buffer, len);
    esp_err_t err = esp_netif_receive(s_netif, copy, len, NULL);
    if (err != ESP_OK) {
        free(copy);
    }
    return err;
}

esp_err_t usb_net_start(void)
{
    if (s_netif) {
        return ESP_OK;
    }

    esp_err_t err = esp_netif_init();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return err;
    }

    /* One address for the USB device, a different one for the lwIP side of
     * the bridge. */
    uint8_t device_mac[6];
    ESP_RETURN_ON_ERROR(usb_mac(device_mac), TAG, "derive USB MAC failed");

    uint8_t lwip_mac[6];
    memcpy(lwip_mac, device_mac, sizeof(lwip_mac));
    lwip_mac[5] ^= 0x01;

    tinyusb_net_config_t net_cfg = {
        .on_recv_callback = netif_receive,
        .free_tx_buffer = NULL,
        .on_init_callback = NULL,
        .user_context = NULL,
    };
    memcpy(net_cfg.mac_addr, device_mac, sizeof(net_cfg.mac_addr));
    ESP_RETURN_ON_ERROR(tinyusb_net_init(&net_cfg), TAG, "tinyusb_net_init failed");

    esp_netif_inherent_config_t base_cfg = {
        .flags = ESP_NETIF_DHCP_SERVER | ESP_NETIF_FLAG_AUTOUP,
        .ip_info = &s_ip,
        .if_key = "usb0",
        .if_desc = "USB NCM",
        .route_prio = 10,
    };
    esp_netif_driver_ifconfig_t driver_cfg = {
        .handle = (void *)1,
        .transmit = netif_transmit,
        .driver_free_rx_buffer = l2_free,
    };
    struct esp_netif_netstack_config stack_cfg = {
        .lwip = {
            .init_fn = ethernetif_init,
            .input_fn = ethernetif_input,
        },
    };
    esp_netif_config_t cfg = {
        .base = &base_cfg,
        .driver = &driver_cfg,
        .stack = &stack_cfg,
    };

    s_netif = esp_netif_new(&cfg);
    ESP_RETURN_ON_FALSE(s_netif, ESP_ERR_NO_MEM, TAG, "esp_netif_new failed");
    ESP_RETURN_ON_ERROR(esp_netif_set_mac(s_netif, lwip_mac), TAG, "set MAC failed");

    uint32_t lease_minutes = 1;
    ESP_RETURN_ON_ERROR(esp_netif_dhcps_option(s_netif, ESP_NETIF_OP_SET,
        IP_ADDRESS_LEASE_TIME, &lease_minutes, sizeof(lease_minutes)),
        TAG, "set DHCP lease failed");

    esp_netif_action_start(s_netif, NULL, 0, NULL);
    ESP_LOGI(TAG, "USB NCM ready at 192.168.7.1/24");
    return ESP_OK;
}
