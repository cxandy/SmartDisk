#include "reader.h"
#include "traffic_math.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "tinyusb_msc.h"

/* Successful payload bytes, not a negotiated USB/WiFi PHY link rate. */
static portMUX_TYPE traffic_mux = portMUX_INITIALIZER_UNLOCKED;
static uint64_t wifi_rx_bytes, wifi_tx_bytes;
static uint64_t last_usb_read, last_usb_write, last_wifi_rx, last_wifi_tx;
static int64_t last_sample_us;
static uint32_t usb_read_bps, usb_write_bps, wifi_rx_bps, wifi_tx_bps;

void traffic_record_wifi_rx(size_t bytes)
{
    portENTER_CRITICAL(&traffic_mux);
    wifi_rx_bytes += bytes;
    portEXIT_CRITICAL(&traffic_mux);
}

void traffic_record_wifi_tx(size_t bytes)
{
    portENTER_CRITICAL(&traffic_mux);
    wifi_tx_bytes += bytes;
    portEXIT_CRITICAL(&traffic_mux);
}

void traffic_get_rates(reader_status_t *out)
{
    uint64_t usb_read = 0, usb_write = 0;
    tinyusb_msc_get_traffic(&usb_read, &usb_write);
    int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&traffic_mux);
    if (!last_sample_us) {
        last_sample_us = now;
        last_usb_read = usb_read; last_usb_write = usb_write;
        last_wifi_rx = wifi_rx_bytes; last_wifi_tx = wifi_tx_bytes;
    } else if (now - last_sample_us >= 500000) {
        int64_t elapsed = now - last_sample_us;
        usb_read_bps = traffic_rate(usb_read, last_usb_read, elapsed);
        usb_write_bps = traffic_rate(usb_write, last_usb_write, elapsed);
        wifi_rx_bps = traffic_rate(wifi_rx_bytes, last_wifi_rx, elapsed);
        wifi_tx_bps = traffic_rate(wifi_tx_bytes, last_wifi_tx, elapsed);
        last_usb_read = usb_read; last_usb_write = usb_write;
        last_wifi_rx = wifi_rx_bytes; last_wifi_tx = wifi_tx_bytes;
        last_sample_us = now;
    }
    out->usb_read_bps = usb_read_bps;
    out->usb_write_bps = usb_write_bps;
    out->wifi_rx_bps = wifi_rx_bps;
    out->wifi_tx_bps = wifi_tx_bps;
    portEXIT_CRITICAL(&traffic_mux);
}
