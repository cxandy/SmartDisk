#include "reader.h"
#include <stdio.h>
#include <string.h>
#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

static const char *TAG = "network";
static SemaphoreHandle_t lock;
static esp_timer_handle_t fallback_timer, reconfigure_timer;
static network_status_t state;
static bool initialized, has_credentials, desired_enabled;
static volatile bool radio_busy;
static esp_err_t apply_enabled(bool enabled);

static void start_fallback_timer(void)
{
    if (!esp_timer_is_active(fallback_timer)) {
        esp_err_t e = esp_timer_start_once(fallback_timer, 30000000);
        if (e != ESP_OK) ESP_LOGW(TAG, "fallback timer: %s", esp_err_to_name(e));
    }
}

static void event_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    xSemaphoreTake(lock, portMAX_DELAY);
    if (!state.enabled) {
        xSemaphoreGive(lock);
        return;
    }
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        if (has_credentials) {
            esp_err_t e = esp_wifi_connect();
            if (e != ESP_OK) ESP_LOGW(TAG, "connect: %s", esp_err_to_name(e));
        }
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        state.sta_connected = false;
        state.ip[0] = 0;
        if (has_credentials) {
            if (!state.ap_active) start_fallback_timer();
            esp_err_t e = esp_wifi_connect();
            if (e != ESP_OK) ESP_LOGW(TAG, "reconnect: %s", esp_err_to_name(e));
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *event = data;
        snprintf(state.ip, sizeof(state.ip), IPSTR, IP2STR(&event->ip_info.ip));
        state.sta_connected = true;
        if (esp_timer_is_active(fallback_timer)) esp_timer_stop(fallback_timer);
        ESP_LOGI(TAG, "Station IP: %s", state.ip);
        /* Retain an already-started AP: a phone may still be configuring it. */
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_AP_START) {
        state.ap_active = true;
        state.ap_clients = 0;
        dns_portal_start();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_AP_STOP) {
        state.ap_active = false;
        state.ap_clients = 0;
        dns_portal_stop();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_AP_STACONNECTED) {
        if (state.ap_clients < 4) state.ap_clients++;
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_AP_STADISCONNECTED) {
        if (state.ap_clients) state.ap_clients--;
    }
    xSemaphoreGive(lock);
}

static void fallback(void *arg)
{
    (void)arg;
    xSemaphoreTake(lock, portMAX_DELAY);
    if (state.enabled && !state.sta_connected && !state.ap_active) {
        /* AP credentials were set before the radio started. */
        esp_err_t e = esp_wifi_set_mode(WIFI_MODE_APSTA);
        if (e == ESP_OK) {
            state.ap_active = true;
            dns_portal_start();
            ESP_LOGI(TAG, "Station unavailable; protected AP %s at %s", state.ap_ssid, state.ap_ip);
        } else {
            ESP_LOGE(TAG, "AP fallback: %s", esp_err_to_name(e));
            start_fallback_timer();
        }
    }
    xSemaphoreGive(lock);
}

static void reconfigure(void *arg)
{
    (void)arg;
    xSemaphoreTake(lock, portMAX_DELAY);
    /* A stale timer must never override an app disable (notably USB suspend). */
    if (desired_enabled && state.enabled) {
        esp_err_t e = apply_enabled(false);
        if (e == ESP_OK) e = apply_enabled(true);
        if (e != ESP_OK) ESP_LOGE(TAG, "reconfigure: %s", esp_err_to_name(e));
    }
    xSemaphoreGive(lock);
}

esp_err_t network_init(void)
{
    if (initialized) return ESP_OK;
    lock = xSemaphoreCreateMutex();
    if (!lock) return ESP_ERR_NO_MEM;
    esp_err_t e = esp_netif_init();
    if (e != ESP_OK) return e;
    e = esp_event_loop_create_default();
    if (e != ESP_OK && e != ESP_ERR_INVALID_STATE) return e;
    esp_netif_t *sta = esp_netif_create_default_wifi_sta();
    esp_netif_t *ap = esp_netif_create_default_wifi_ap();
    if (!sta || !ap) return ESP_ERR_NO_MEM;
    e = esp_netif_set_hostname(sta, "tfreader");
    if (e != ESP_OK) return e;
    wifi_init_config_t config = WIFI_INIT_CONFIG_DEFAULT();
    e = esp_wifi_init(&config);
    if (e != ESP_OK) return e;
    e = esp_wifi_set_storage(WIFI_STORAGE_RAM);
    if (e != ESP_OK) return e;
    esp_timer_create_args_t args = {.callback = fallback, .name = "wifi_fallback"};
    e = esp_timer_create(&args, &fallback_timer);
    if (e != ESP_OK) return e;
    args.callback = reconfigure;
    args.name = "wifi_reconfig";
    e = esp_timer_create(&args, &reconfigure_timer);
    if (e != ESP_OK) return e;
    e = esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, event_handler, NULL);
    if (e != ESP_OK) return e;
    e = esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, event_handler, NULL);
    if (e != ESP_OK) return e;
    uint8_t mac[6];
    e = esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
    if (e != ESP_OK) return e;
    snprintf(state.ap_ssid, sizeof(state.ap_ssid), "TFReader-%02X%02X%02X", mac[3], mac[4], mac[5]);
    strlcpy(state.ap_ip, "192.168.4.1", sizeof(state.ap_ip));
    initialized = true;
    return ESP_OK;
}

esp_err_t network_set_enabled(bool enabled)
{
    if (!initialized) return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(lock, portMAX_DELAY);
    desired_enabled = enabled;
    esp_err_t e = apply_enabled(enabled);
    xSemaphoreGive(lock);
    return e;
}

/* Called only with lock held. Internal reconfiguration preserves desired_enabled. */
static esp_err_t apply_enabled(bool enabled)
{
    if (state.enabled == enabled) return ESP_OK;
    esp_err_t e = ESP_OK;
    if (!enabled) {
        state.enabled = false;
        if (esp_timer_is_active(fallback_timer)) esp_timer_stop(fallback_timer);
        if (esp_timer_is_active(reconfigure_timer)) esp_timer_stop(reconfigure_timer);
        dns_portal_stop();
        e = esp_wifi_stop();
        state.ap_active = state.sta_connected = false;
        state.ap_clients = 0;
        state.ip[0] = 0;
    } else {
        reader_settings_t settings;
        settings_get(&settings);
        has_credentials = settings.wifi_ssid[0] != 0;
        strlcpy(state.ssid, settings.wifi_ssid, sizeof(state.ssid));
        wifi_config_t ap = {0}, sta = {0};
        strlcpy((char *)ap.ap.ssid, state.ap_ssid, sizeof(ap.ap.ssid));
        ap.ap.ssid_len = strlen(state.ap_ssid);
        strlcpy((char *)ap.ap.password, settings.device_password, sizeof(ap.ap.password));
        ap.ap.channel = 6;
        ap.ap.max_connection = 4;
        ap.ap.authmode = WIFI_AUTH_WPA2_PSK;
        ap.ap.pmf_cfg.capable = true;
        ap.ap.pmf_cfg.required = false;
        /* SSIDs may occupy all 32 bytes and need not be NUL terminated. */
        memcpy(sta.sta.ssid, settings.wifi_ssid, strlen(settings.wifi_ssid));
        memcpy(sta.sta.password, settings.wifi_password, strlen(settings.wifi_password));
        sta.sta.threshold.authmode = settings.wifi_password[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
        sta.sta.pmf_cfg.capable = true;
        e = esp_wifi_set_mode(WIFI_MODE_APSTA);
        if (e == ESP_OK) e = esp_wifi_set_config(WIFI_IF_AP, &ap);
        if (e == ESP_OK && has_credentials) e = esp_wifi_set_config(WIFI_IF_STA, &sta);
        /* AP-only mode still starts the station interface so the web UI can
         * scan for nearby networks without restarting the running hotspot. */
        if (e == ESP_OK) e = esp_wifi_set_mode(has_credentials ? WIFI_MODE_STA : WIFI_MODE_APSTA);
        if (e == ESP_OK) {
            state.enabled = true;
            e = esp_wifi_start();
            if (e != ESP_OK) state.enabled = false;
        }
        if (e == ESP_OK) {
            /* Modem power saving keeps USB powered operation conservative. */
            esp_err_t ps = esp_wifi_set_ps(WIFI_PS_MIN_MODEM);
            if (ps != ESP_OK) ESP_LOGW(TAG, "power save: %s", esp_err_to_name(ps));
            state.ap_active = !has_credentials;
            if (state.ap_active) dns_portal_start();
            else dns_portal_stop();
            if (has_credentials) start_fallback_timer();
        }
        memset(&settings, 0, sizeof(settings));
    }
    return e;
}

void network_get_status(network_status_t *out)
{
    if (!lock) { memset(out, 0, sizeof(*out)); return; }
    xSemaphoreTake(lock, portMAX_DELAY);
    *out = state;
    xSemaphoreGive(lock);
    if (out->sta_connected) {
        wifi_ap_record_t ap = {0};
        if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) out->rssi_dbm = ap.rssi;
    }
}

void network_reconfigure(void)
{
    if (!initialized) return;
    /* Allow the credential-save response to reach the browser first. */
    if (esp_timer_is_active(reconfigure_timer)) esp_timer_stop(reconfigure_timer);
    esp_err_t e = esp_timer_start_once(reconfigure_timer, 750000);
    if (e != ESP_OK) ESP_LOGW(TAG, "reconfiguration timer: %s", esp_err_to_name(e));
}

esp_err_t network_scan(wifi_scan_item_t *out, size_t max, size_t *count)
{
    if (!initialized) return ESP_ERR_INVALID_STATE;
    if (!out || !count || max == 0) return ESP_ERR_INVALID_ARG;
    *count = 0;
    xSemaphoreTake(lock, portMAX_DELAY);
    bool ready = state.enabled && !radio_busy;
    if (ready) radio_busy = true;
    xSemaphoreGive(lock);
    if (!ready) return ESP_ERR_INVALID_STATE;

    wifi_scan_config_t config = {0};
    config.show_hidden = false;
    config.scan_type = WIFI_SCAN_TYPE_ACTIVE;
    config.scan_time.active.min = 100;
    config.scan_time.active.max = 300;
    esp_err_t result = esp_wifi_scan_start(&config, true);
    if (result == ESP_OK) {
        wifi_ap_record_t records[32];
        uint16_t number = 32;
        esp_err_t got = esp_wifi_scan_get_ap_records(&number, records);
        if (got == ESP_OK || got == ESP_FAIL) { /* ESP_FAIL: no AP found. */
            result = ESP_OK;
            for (uint16_t i = 0; i < number; ++i) {
                const wifi_ap_record_t *ap = &records[i];
                if (!ap->ssid[0]) continue;
                size_t existing = 0;
                for (; existing < *count; ++existing)
                    if (!strncmp(out[existing].ssid, (const char *)ap->ssid, sizeof(out[existing].ssid))) break;
                wifi_scan_item_t item = {0};
                /* SSIDs may use all 32 bytes without a NUL terminator. */
                memcpy(item.ssid, ap->ssid, 32);
                item.ssid[32] = 0;
                item.rssi = ap->rssi;
                item.channel = ap->primary;
                item.secure = ap->authmode != WIFI_AUTH_OPEN;
                if (existing < *count) {
                    if (item.rssi > out[existing].rssi) out[existing] = item;
                    continue;
                }
                if (*count >= max) continue;
                size_t position = *count;
                while (position > 0 && out[position - 1].rssi < item.rssi) {
                    out[position] = out[position - 1];
                    --position;
                }
                out[position] = item;
                ++*count;
            }
        } else {
            esp_wifi_clear_ap_list();
            result = got;
        }
    }

    xSemaphoreTake(lock, portMAX_DELAY);
    radio_busy = false;
    xSemaphoreGive(lock);
    return result;
}

esp_err_t network_test_wifi(const char *ssid, const char *password,
                            char *ip, size_t ip_size, uint32_t timeout_ms)
{
    if (!initialized || !ssid || !password || !ssid[0]) return ESP_ERR_INVALID_ARG;
    if (strlen(ssid) > 32 || strlen(password) > 63) return ESP_ERR_INVALID_ARG;
    if (timeout_ms < 5000) timeout_ms = 5000;
    if (timeout_ms > 30000) timeout_ms = 30000;
    if (ip && ip_size) ip[0] = 0;

    xSemaphoreTake(lock, portMAX_DELAY);
    bool ready = state.enabled && !radio_busy;
    if (ready) {
        radio_busy = true;
        state.wifi_test = 1;
        if (esp_timer_is_active(fallback_timer)) esp_timer_stop(fallback_timer);
        if (esp_timer_is_active(reconfigure_timer)) esp_timer_stop(reconfigure_timer);
    }
    xSemaphoreGive(lock);
    if (!ready) return ESP_ERR_INVALID_STATE;

    wifi_config_t sta = {0};
    memcpy(sta.sta.ssid, ssid, strlen(ssid));
    memcpy(sta.sta.password, password, strlen(password));
    sta.sta.threshold.authmode = password[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    sta.sta.pmf_cfg.capable = true;

    /* APSTA keeps the hotspot reachable while the station tries the new
     * network, so a phone configuring the device does not lose the page. */
    esp_err_t result = esp_wifi_set_mode(WIFI_MODE_APSTA);
    if (result == ESP_OK) result = esp_wifi_set_config(WIFI_IF_STA, &sta);
    if (result == ESP_OK) {
        esp_err_t disconnected = esp_wifi_disconnect();
        if (disconnected != ESP_OK && disconnected != ESP_ERR_WIFI_NOT_CONNECT)
            ESP_LOGW(TAG, "test disconnect: %s", esp_err_to_name(disconnected));
        result = esp_wifi_connect();
    }

    bool connected = false;
    if (result == ESP_OK) {
        for (uint32_t waited = 0; waited < timeout_ms; waited += 100) {
            vTaskDelay(pdMS_TO_TICKS(100));
            network_status_t current;
            network_get_status(&current);
            if (current.sta_connected && current.ip[0]) {
                connected = true;
                if (ip && ip_size) strlcpy(ip, current.ip, ip_size);
                break;
            }
        }
        if (!connected) result = ESP_ERR_TIMEOUT;
    }

    if (!connected) {
        /* Put the saved network back immediately instead of waiting for the
         * deferred reconfigure timer (the caller keeps the old credentials). */
        xSemaphoreTake(lock, portMAX_DELAY);
        esp_err_t restored = apply_enabled(false);
        if (restored == ESP_OK) restored = apply_enabled(true);
        xSemaphoreGive(lock);
        if (restored != ESP_OK) ESP_LOGE(TAG, "restore after Wi-Fi test: %s", esp_err_to_name(restored));
    } else {
        /* The credentials work. Keep the station on the new network, drop the
         * test hotspot and arm the fallback timer as if the settings had
         * already been applied; the caller persists them right away. */
        xSemaphoreTake(lock, portMAX_DELAY);
        has_credentials = true;
        strlcpy(state.ssid, ssid, sizeof(state.ssid));
        start_fallback_timer();
        xSemaphoreGive(lock);
        esp_err_t mode = esp_wifi_set_mode(WIFI_MODE_STA);
        if (mode != ESP_OK) ESP_LOGW(TAG, "STA-only after test: %s", esp_err_to_name(mode));
    }

    xSemaphoreTake(lock, portMAX_DELAY);
    radio_busy = false;
    state.wifi_test = connected ? 2 : 3;
    xSemaphoreGive(lock);
    return result;
}

void network_clear_wifi_test(void)
{
    if (!initialized) return;
    xSemaphoreTake(lock, portMAX_DELAY);
    if (state.wifi_test > 1) state.wifi_test = 0;
    xSemaphoreGive(lock);
}
