#include "reader.h"
#include "web_path.h"
#include <string.h>
#include "nvs.h"
#include "nvs_flash.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#define SETTINGS_SCHEMA 6u
typedef struct { uint32_t schema; reader_settings_t value; } settings_blob_t;
typedef struct {
    int x_offset, y_offset, rotation;
    bool mirror_x, mirror_y, bgr, invert;
    int brightness;
    bool calibrated;
} display_config_v3_t;
_Static_assert(sizeof(display_config_v3_t) == sizeof(display_config_t),
               "Theme flag must fit the old NVS display padding");
static settings_blob_t current;
static SemaphoreHandle_t lock;
static nvs_handle_t handle;
/* Separate key keeps the schema-5 credentials/display blob byte-compatible. */
static reader_smb_config_t current_smb;
static esp_err_t load_smb(void)
{
    memset(&current_smb, 0, sizeof(current_smb));
    strcpy(current_smb.share_name, "TFTEST");
    strcpy(current_smb.directory, "/smb-test");
    reader_smb_config_t loaded = {0};
    size_t size = sizeof(loaded);
    esp_err_t err = nvs_get_blob(handle, "smb_config", &loaded, &size);
    if (err == ESP_ERR_NVS_NOT_FOUND) return ESP_OK;
    if (err != ESP_OK) return err;
    if (size != sizeof(loaded) || !settings_valid_smb(&loaded)) return ESP_ERR_INVALID_VERSION;
    current_smb = loaded;
    return ESP_OK;
}


static bool valid_display(const display_config_t *d)
{
    /* x_offset, y_offset and bgr are kept in the NVS layout for upgrades but
     * are meaningless on the fixed 128x64 monochrome panel. */
    return d && d->x_offset >= 0 && d->x_offset <= 52 &&
           d->y_offset >= 0 && d->y_offset <= 2 &&
           (d->rotation == 0 || d->rotation == 90 ||
            d->rotation == 180 || d->rotation == 270) &&
           d->brightness >= 0 && d->brightness <= 100;
}

static display_config_t default_display(void)
{
    return (display_config_t){
        .x_offset = 0, .y_offset = 0, .rotation = 0,
        .bgr = false, .invert = false, .brightness = 100,
        .calibrated = false, .dark_theme = false
    };
}

static esp_err_t save_locked(const settings_blob_t *next)
{
    esp_err_t err = nvs_set_blob(handle, "config", next, sizeof(*next));
    if (err == ESP_OK) err = nvs_commit(handle);
    if (err == ESP_OK) current = *next;
    return err;
}

esp_err_t settings_init(void)
{
    lock = xSemaphoreCreateMutex();
    if (!lock) return ESP_ERR_NO_MEM;
    memset(&current, 0, sizeof(current));
    current.schema = SETTINGS_SCHEMA;
    current.value.display = default_display();
    esp_err_t err = nvs_flash_init();
    /* An incompatible/full NVS is an explicit service error, never an automatic erase. */
    if (err != ESP_OK) return err;
    err = nvs_open("reader", NVS_READWRITE, &handle);
    if (err != ESP_OK) return err;
    err = load_smb();
    if (err != ESP_OK) return err;
    settings_blob_t loaded = {0};
    size_t size = sizeof(loaded);
    err = nvs_get_blob(handle, "config", &loaded, &size);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        strcpy(current.value.device_password, "12345678");
        return save_locked(&current);
    }
    if (err != ESP_OK) return err;
    if (size != sizeof(loaded) ||
        (loaded.schema != 1u && loaded.schema != 2u && loaded.schema != 3u &&
         loaded.schema != 4u && loaded.schema != 5u &&
         loaded.schema != SETTINGS_SCHEMA) ||
        !valid_display(&loaded.value.display) ||
        !memchr(loaded.value.wifi_ssid, 0, sizeof(loaded.value.wifi_ssid)) ||
        !memchr(loaded.value.wifi_password, 0, sizeof(loaded.value.wifi_password)) ||
        loaded.value.device_password[READER_PASSWORD_LEN] != 0 ||
        !settings_valid_password(loaded.value.device_password))
        return ESP_ERR_INVALID_VERSION;
    if (loaded.schema != SETTINGS_SCHEMA) {
        /* Every older profile targeted the colour TFT with its own geometry;
         * the OLED starts from panel defaults. Wi-Fi and device credentials
         * survive (schema 5 introduced user-chosen passwords). */
        if (loaded.schema < 5u)
            strcpy(loaded.value.device_password, "12345678");
        loaded.value.display = default_display();
        loaded.schema = SETTINGS_SCHEMA;
        return save_locked(&loaded);
    }
    current = loaded;
    return ESP_OK;
}

void settings_get(reader_settings_t *out)
{
    if (!out) return;
    if (!lock) { memset(out, 0, sizeof(*out)); return; }
    xSemaphoreTake(lock, portMAX_DELAY);
    *out = current.value;
    xSemaphoreGive(lock);
}

esp_err_t settings_set_wifi(const char *ssid, const char *password)
{
    if (!ssid || !password || strlen(ssid) > 32 || strlen(password) > 64)
        return ESP_ERR_INVALID_ARG;
    size_t len = strlen(password);
    if (len > 0 && len < 8) return ESP_ERR_INVALID_ARG;
    if (len == 64) {
        for (size_t i = 0; i < len; i++)
            if (!((password[i] >= '0' && password[i] <= '9') ||
                  (password[i] >= 'a' && password[i] <= 'f') ||
                  (password[i] >= 'A' && password[i] <= 'F'))) return ESP_ERR_INVALID_ARG;
    }
    xSemaphoreTake(lock, portMAX_DELAY);
    settings_blob_t next = current;
    strlcpy(next.value.wifi_ssid, ssid, sizeof(next.value.wifi_ssid));
    strlcpy(next.value.wifi_password, password, sizeof(next.value.wifi_password));
    esp_err_t err = save_locked(&next);
    xSemaphoreGive(lock);
    return err;
}

esp_err_t settings_reset_wifi(void) { return settings_set_wifi("", ""); }

esp_err_t settings_set_display(const display_config_t *config)
{
    if (!valid_display(config)) return ESP_ERR_INVALID_ARG;
    xSemaphoreTake(lock, portMAX_DELAY);
    settings_blob_t next = current;
    next.value.display = *config;
    esp_err_t err = save_locked(&next);
    xSemaphoreGive(lock);
    return err;
}

bool settings_valid_password(const char *password)
{
    if (!password) return false;
    size_t length = strlen(password);
    if (length < 8 || length > READER_PASSWORD_LEN) return false;
    for (size_t i = 0; i < length; i++)
        if ((unsigned char)password[i] < 33 || (unsigned char)password[i] > 126) return false;
    return true;
}
esp_err_t settings_set_password(const char *password)
{
    if (!settings_valid_password(password)) return ESP_ERR_INVALID_ARG;
    xSemaphoreTake(lock, portMAX_DELAY);
    settings_blob_t next = current;
    memset(next.value.device_password, 0, sizeof(next.value.device_password));
    strlcpy(next.value.device_password, password, sizeof(next.value.device_password));
    esp_err_t err = save_locked(&next);
    xSemaphoreGive(lock);
    return err;
}

bool settings_valid_smb(const reader_smb_config_t *config)
{
    if (!config || !memchr(config->share_name, 0, sizeof(config->share_name)) ||
        !memchr(config->directory, 0, sizeof(config->directory))) return false;
    size_t n = strlen(config->share_name);
    if (!n || n > 31) return false;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = config->share_name[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '-' || c == '_')) return false;
    }
    return web_valid_path(config->directory, sizeof(config->directory));
}
void settings_get_smb(reader_smb_config_t *out)
{
    if (!out) return;
    xSemaphoreTake(lock, portMAX_DELAY);
    *out = current_smb;
    xSemaphoreGive(lock);
}
esp_err_t settings_set_smb(const reader_smb_config_t *config)
{
    if (!settings_valid_smb(config)) return ESP_ERR_INVALID_ARG;
    xSemaphoreTake(lock, portMAX_DELAY);
    esp_err_t err = nvs_set_blob(handle, "smb_config", config, sizeof(*config));
    if (err == ESP_OK) err = nvs_commit(handle);
    if (err == ESP_OK) current_smb = *config;
    xSemaphoreGive(lock);
    return err;
}
