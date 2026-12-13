#include "reader.h"
#include <stdio.h>
#include <string.h>
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "reader";
static portMUX_TYPE app_lock = portMUX_INITIALIZER_UNLOCKED;
static TaskHandle_t control_task;
static bool adapter_mode, reset_network_pending;
static int ota_progress = -1;
static char message[96] = "Starting";

void app_set_message(const char *value)
{
    portENTER_CRITICAL(&app_lock);
    strlcpy(message, value ? value : "", sizeof(message));
    portEXIT_CRITICAL(&app_lock);
}

void app_set_ota_progress(int progress)
{
    portENTER_CRITICAL(&app_lock);
    ota_progress = progress;
    portEXIT_CRITICAL(&app_lock);
}

void app_get_status(reader_status_t *out)
{
    if (!out) return;
    memset(out, 0, sizeof(*out));
    storage_get_status(&out->storage);
    network_get_status(&out->network);
    out->uptime_seconds = (uint64_t)esp_timer_get_time() / 1000000;
    traffic_get_rates(out);
    out->smb_enabled = reader_smb_enabled();
    out->smb_ready = reader_smb_ready();
    display_get_panel_status(out);
    portENTER_CRITICAL(&app_lock);
    out->adapter_mode = adapter_mode;
    out->ota_progress = ota_progress;
    strlcpy(out->message, message, sizeof(out->message));
    portEXIT_CRITICAL(&app_lock);
}

void app_on_storage_mode(reader_mode_t mode)
{
    if (mode == READER_USB) {
        portENTER_CRITICAL(&app_lock);
        adapter_mode = false;
        portEXIT_CRITICAL(&app_lock);
    }
    if (control_task) xTaskNotifyGive(control_task);
}

void app_on_usb_state(bool configured, bool suspended)
{
    (void)suspended;
    if (configured) {
        portENTER_CRITICAL(&app_lock);
        adapter_mode = false;
        portEXIT_CRITICAL(&app_lock);
    }
    if (control_task) xTaskNotifyGive(control_task);
}

esp_err_t app_request_mode(bool wifi, bool adapter_override)
{
    storage_status_t st;
    storage_get_status(&st);
    esp_err_t err = wifi ? storage_request_wifi(adapter_override) : storage_request_usb();
    if (err == ESP_OK && wifi && adapter_override && !st.usb_configured && !st.usb_suspended) {
        portENTER_CRITICAL(&app_lock);
        adapter_mode = true;
        portEXIT_CRITICAL(&app_lock);
    }
    if (control_task) xTaskNotifyGive(control_task);
    return err;
}

esp_err_t app_request_toggle(void)
{
    storage_status_t st;
    storage_get_status(&st);
    return app_request_mode(st.mode != READER_WIFI, false);
}

void app_reset_network(void)
{
    portENTER_CRITICAL(&app_lock);
    reset_network_pending = true;
    portEXIT_CRITICAL(&app_lock);
    if (control_task) xTaskNotifyGive(control_task);
}

static bool pending_ota(void)
{
    esp_ota_img_states_t state;
    return esp_ota_get_state_partition(esp_ota_get_running_partition(), &state) == ESP_OK &&
           state == ESP_OTA_IMG_PENDING_VERIFY;
}

static void init_failure(const char *stage, esp_err_t err)
{
    char text[96];
    snprintf(text, sizeof(text), "%s failed: %s", stage, esp_err_to_name(err));
    app_set_message(text);
    ESP_LOGE(TAG, "%s", text);
    if (pending_ota()) esp_ota_mark_app_invalid_rollback_and_reboot();
    /* TinyUSB and diagnostics may already exist: never leave a dangling task handle. */
    for (;;) ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000));
}

void app_main(void)
{
    control_task = xTaskGetCurrentTaskHandle();
    diagnostics_init();
    esp_err_t err = settings_init();
    if (err != ESP_OK) {
        /* Preserve the bad NVS for diagnosis. A safe RAM display profile and USB CDC
           expose the error, but networking/buttons remain disabled in service mode. */
        (void)display_init();
        (void)storage_init();
        init_failure("Settings / NVS service required", err);
    }
    err = display_init();
    if (err != ESP_OK) ESP_LOGE(TAG, "OLED initialization: %s; use CDC setup", esp_err_to_name(err));
    err = network_init();
    if (err != ESP_OK) { init_failure("Network manager", err); return; }
    err = web_init();
    if (err != ESP_OK) { init_failure("Web manager", err); return; }
    err = storage_init();
    if (err != ESP_OK) { init_failure("USB/storage manager", err); return; }
    err = buttons_init();
    if (err != ESP_OK) { init_failure("Buttons", err); return; }
    ESP_LOGI(TAG, "Wireless USB Drive %s, final PCB 2026-10-22", READER_VERSION);
    app_set_message("USB ready; CENTER requests WiFi");
    bool network_running = false;
    bool boot_confirmed = !pending_ota();
    int64_t retry_after = 0;
    for (;;) {
        storage_status_t st;
        storage_get_status(&st);
        portENTER_CRITICAL(&app_lock);
        bool adapter = adapter_mode;
        bool reset_network = reset_network_pending;
        reset_network_pending = false;
        portEXIT_CRITICAL(&app_lock);
        if (reset_network && st.mode == READER_WIFI) {
            err = settings_reset_wifi();
            if (err == ESP_OK) { network_reconfigure(); app_set_message("WiFi settings cleared; connect to AP"); }
            else app_set_message("Cannot save WiFi settings");
        }
        /* Keep existing transfers alive while the storage task drains their leases. */
        bool want_network = (st.mode == READER_WIFI || (st.mode == READER_SWITCHING && network_running)) &&
                            ((st.usb_configured && !st.usb_suspended) || (adapter && !st.usb_suspended));
        int64_t now = esp_timer_get_time();
        if (want_network != network_running && now >= retry_after) {
            if (want_network) {
                err = network_set_enabled(true);
                if (err == ESP_OK) err = web_start();
                if (err == ESP_OK) {
                    network_running = true;
                    app_set_message("WiFi file manager ready");
                } else {
                    network_set_enabled(false);
                    web_stop();
                    ESP_LOGE(TAG, "Network start: %s", esp_err_to_name(err));
                    app_set_message("Network failed; retrying");
                    retry_after = now + 5000000;
                }
            } else {
                if(reader_smb_stop()!=ESP_OK)ESP_LOGW(TAG,"SMB shutdown still draining storage");
                network_set_enabled(false);
                web_stop();
                network_running = false;
                app_set_message(st.usb_suspended ? "USB suspended; WiFi paused" : "USB mode");
            }
        }
        if(network_running && st.mode==READER_WIFI && st.fs_mounted && !st.ota_active){
            esp_err_t smb_err=reader_smb_start();
            if(smb_err!=ESP_OK && smb_err!=ESP_ERR_INVALID_STATE)ESP_LOGW(TAG,"SMB start: %s",esp_err_to_name(smb_err));
        }
        /* The removable card, external AP and OLED panel are not boot-health requirements. */
        if (!boot_confirmed && now > 10000000) {
            err = esp_ota_mark_app_valid_cancel_rollback();
            if (err == ESP_OK) { boot_confirmed = true; ESP_LOGI(TAG, "OTA application confirmed"); }
            else init_failure("OTA confirmation", err);
        }
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(200));
    }
}
