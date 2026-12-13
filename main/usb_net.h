#pragma once

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Start the USB NCM network interface.
 *
 * Requires TinyUSB to be installed and CONFIG_TINYUSB_NET_MODE_NCM enabled.
 * Creates an lwIP Ethernet netif at 192.168.7.1/24 with a DHCP server, so a
 * USB host can reach the device without Wi-Fi.
 */
esp_err_t usb_net_start(void);

/**
 * Format the USB-side NCM MAC address as 12 uppercase hex digits.
 *
 * Call before tinyusb_driver_install() to seed the NCM MAC string descriptor,
 * so early host enumeration never sees an empty MAC string.
 *
 * @param out Output buffer of at least 18 bytes.
 */
void usb_net_mac_string(char out[18]);

#ifdef __cplusplus
}
#endif
