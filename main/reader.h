#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#define READER_VERSION "1.10.0"
#define READER_PROJECT "wireless_tf_reader"
#define READER_MOUNT "/sdcard"
#define READER_PATH_MAX 512
#define READER_PASSWORD_LEN 16

typedef enum { READER_USB, READER_WIFI, READER_WAIT_EJECT, READER_SWITCHING } reader_mode_t;
typedef struct {
    int x_offset, y_offset, rotation;
    bool mirror_x, mirror_y, bgr, invert;
    int brightness;
    bool calibrated;
    bool dark_theme;
} display_config_t;
typedef struct {
    char share_name[32];
    char directory[121]; /* Canonical card-relative path, including leading slash. */
} reader_smb_config_t;

typedef struct {
    char wifi_ssid[33], wifi_password[65];
    char device_password[READER_PASSWORD_LEN + 1];
    display_config_t display;
} reader_settings_t;
typedef struct {
    reader_mode_t mode;
    bool card_present, fs_mounted, usb_configured, usb_suspended;
    bool busy, ota_active, awaiting_eject;
    uint64_t capacity_bytes, free_bytes;
    unsigned file_leases;
    char card_state[80], filesystem[20];
} storage_status_t;
typedef struct {
    bool enabled, ap_active, sta_connected;
    unsigned ap_clients;
    int rssi_dbm;
    /* 0 idle, 1 testing, 2 last test succeeded, 3 last test failed. */
    uint8_t wifi_test;
    char ssid[33], ip[16], ap_ssid[33], ap_ip[16];
} network_status_t;
typedef struct {
    char ssid[33];
    int8_t rssi;
    uint8_t channel;
    bool secure;
} wifi_scan_item_t;
typedef struct {
    storage_status_t storage;
    network_status_t network;
    bool adapter_mode;
    int ota_progress;
    bool smb_enabled, smb_ready;
    int display_level;          /* requested brightness 0..100 */
    uint32_t display_contrast;  /* SH1106 contrast byte 0..255 */
    bool display_ready, display_on;
    int display_error;
    uint64_t uptime_seconds;
    uint32_t usb_read_bps, usb_write_bps, wifi_rx_bps, wifi_tx_bps;
    char message[96];
} reader_status_t;

/* Settings copy-out: callers never retain mutable global pointers. */
esp_err_t settings_init(void);
void settings_get(reader_settings_t *out);
esp_err_t settings_set_wifi(const char *ssid, const char *password);
esp_err_t settings_reset_wifi(void);
void settings_get_smb(reader_smb_config_t *out);
bool settings_valid_smb(const reader_smb_config_t *config);
esp_err_t settings_set_smb(const reader_smb_config_t *config);
bool settings_valid_password(const char *password);
esp_err_t settings_set_password(const char *password);
esp_err_t settings_set_display(const display_config_t *config);

/* Single storage owner. All filesystem users MUST hold a lease. */
esp_err_t storage_init(void);
void storage_get_status(storage_status_t *out);
esp_err_t storage_request_wifi(bool adapter_override);
esp_err_t storage_request_usb(void);
esp_err_t storage_request_rescan(void);
esp_err_t storage_request_eject(void);
esp_err_t storage_request_restart(void);
esp_err_t storage_acquire(void);
void storage_release(bool io_error);
/* FatFs volume number of the app-mounted card, or -1 when not mounted.
 * Call only while holding a storage lease. */
int storage_fatfs_drive(void);
esp_err_t storage_begin_ota(uint32_t timeout_ms);
void storage_end_ota(void);
void storage_refresh_capacity(void);
/* USB/service callbacks post app events; they must not call network APIs. */
void app_on_storage_mode(reader_mode_t mode);
void app_on_usb_state(bool configured, bool suspended);
size_t usb_console_write(const char *data, size_t len);

/* Networking and HTTP server are stopped/resumed by the app control task. */
esp_err_t network_init(void);
esp_err_t network_set_enabled(bool enabled);
void network_get_status(network_status_t *out);
void network_reconfigure(void);
/* Scan for nearby 2.4 GHz networks (strongest first, one entry per SSID). */
esp_err_t network_scan(wifi_scan_item_t *out, size_t max, size_t *count);
/* Try new credentials before they are saved. On success the station is left
 * connected to the new network; the caller must then persist the settings and
 * call network_reconfigure(). On failure the previous network is restored. */
esp_err_t network_test_wifi(const char *ssid, const char *password,
                            char *ip, size_t ip_size, uint32_t timeout_ms);
/* Reset the last test result after the web UI has reported it once. */
void network_clear_wifi_test(void);
esp_err_t dns_portal_start(void);
void dns_portal_stop(void);
esp_err_t web_init(void);
esp_err_t web_start(void);
void web_stop(void);
esp_err_t reader_smb_start(void);
esp_err_t reader_smb_stop(void);
bool reader_smb_ready(void);
bool reader_smb_enabled(void);
void reader_smb_set_enabled(bool enabled);

esp_err_t display_init(void);
void display_get_panel_status(reader_status_t *out);
void display_set_test_pattern(bool enabled);
void display_reload_config(void);
void display_step_page(int direction);
esp_err_t display_confirm(void);
esp_err_t buttons_init(void);

void diagnostics_init(void);
size_t diagnostics_read(char *buffer, size_t size);
void diagnostics_console_receive(const uint8_t *data, size_t len);
void app_get_status(reader_status_t *out);
void app_set_message(const char *message);
void app_set_ota_progress(int progress);
void traffic_record_wifi_rx(size_t bytes);
void traffic_record_wifi_tx(size_t bytes);
void traffic_get_rates(reader_status_t *out);
esp_err_t app_request_mode(bool wifi, bool adapter_override);
esp_err_t app_request_toggle(void);
void app_reset_network(void);
