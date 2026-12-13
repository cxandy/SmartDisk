#include "reader.h"
#include "web_path.h"
#include "file_commit.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include "cJSON.h"
#include "esp_app_desc.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "ff.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "lwip/sockets.h"

#define IO_BUFFER_SIZE 8192
#define JSON_LIMIT 2048
#define TOKEN_BYTES 32
#define TOKEN_HEX_LEN (TOKEN_BYTES * 2)
#define SESSION_COUNT 4
#define SESSION_TTL_US (8LL * 60 * 60 * 1000000)
#define FULL_PATH_SIZE (READER_PATH_MAX + sizeof(READER_MOUNT))
#define FAT_PATH_SIZE (READER_PATH_MAX + 8)

extern const unsigned char index_html_start[] asm("_binary_index_html_start");
extern const unsigned char index_html_end[] asm("_binary_index_html_end");
static const char *TAG = "web";
static httpd_handle_t server;
static QueueHandle_t work_queue;
static SemaphoreHandle_t worker_free;
static portMUX_TYPE worker_lock = portMUX_INITIALIZER_UNLOCKED;
static bool stopping, reboot_pending;
static int worker_socket = -1;
static TaskHandle_t worker_task_handle;

typedef struct {
    char token[TOKEN_HEX_LEN + 1], csrf[TOKEN_HEX_LEN + 1];
    int64_t expires;
} session_t;
static session_t sessions[SESSION_COUNT];
static unsigned bad_logins;
static int64_t login_allowed_at;
typedef esp_err_t (*request_fn_t)(httpd_req_t *);
typedef struct { httpd_req_t *request; request_fn_t function; } work_t;

static bool is_stopping(void)
{
    portENTER_CRITICAL(&worker_lock);
    bool result = stopping;
    portEXIT_CRITICAL(&worker_lock);
    return result;
}

static void response_headers(httpd_req_t *req)
{
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "X-Content-Type-Options", "nosniff");
    httpd_resp_set_hdr(req, "X-Frame-Options", "DENY");
    httpd_resp_set_hdr(req, "Referrer-Policy", "no-referrer");
}

static esp_err_t json_response(httpd_req_t *req, cJSON *object)
{
    if (!object) return ESP_ERR_NO_MEM;
    char *text = cJSON_PrintUnformatted(object);
    cJSON_Delete(object);
    if (!text) return ESP_ERR_NO_MEM;
    response_headers(req);
    httpd_resp_set_type(req, "application/json; charset=utf-8");
    esp_err_t result = httpd_resp_sendstr(req, text);
    free(text);
    return result;
}

static esp_err_t failure(httpd_req_t *req, const char *status, const char *message)
{
    cJSON *object = cJSON_CreateObject();
    cJSON_AddStringToObject(object, "error", message);
    httpd_resp_set_status(req, status);
    httpd_resp_set_hdr(req, "Connection", "close");
    json_response(req, object);
    /* Close rejected bodies as well, rather than leaving unread upload data. */
    return ESP_FAIL;
}

static esp_err_t ok(httpd_req_t *req, const char *message)
{
    cJSON *object = cJSON_CreateObject();
    cJSON_AddBoolToObject(object, "ok", true);
    if (message) cJSON_AddStringToObject(object, "message", message);
    return json_response(req, object);
}

static bool equal_secret(const char *a, const char *b, size_t n)
{
    unsigned difference = 0;
    for (size_t i = 0; i < n; ++i) difference |= (unsigned char)a[i] ^ (unsigned char)b[i];
    return difference == 0;
}

static void random_token(char *out)
{
    uint8_t bytes[TOKEN_BYTES];
    static const char hex[] = "0123456789abcdef";
    esp_fill_random(bytes, sizeof(bytes));
    for (size_t i = 0; i < sizeof(bytes); ++i) {
        out[2 * i] = hex[bytes[i] >> 4];
        out[2 * i + 1] = hex[bytes[i] & 15];
    }
    out[TOKEN_HEX_LEN] = 0;
}

static bool same_origin(httpd_req_t *req)
{
    char origin[160], host[128], expected[160], site[32];
    size_t origin_length = httpd_req_get_hdr_value_len(req, "Origin");
    if (httpd_req_get_hdr_value_str(req, "Sec-Fetch-Site", site, sizeof(site)) == ESP_OK &&
        strcmp(site, "cross-site") == 0) return false;
    /* Non-browser tooling may omit Origin, but still needs a session and CSRF. */
    if (!origin_length) return true;
    if (origin_length >= sizeof(origin) ||
        httpd_req_get_hdr_value_str(req, "Origin", origin, sizeof(origin)) != ESP_OK ||
        httpd_req_get_hdr_value_str(req, "Host", host, sizeof(host)) != ESP_OK) return false;
    snprintf(expected, sizeof(expected), "http://%s", host);
    return strcmp(origin, expected) == 0;
}

static session_t *authenticate(httpd_req_t *req, bool mutating)
{
    char cookie[512], csrf[TOKEN_HEX_LEN + 1], token[TOKEN_HEX_LEN + 1] = {0};
    if (!same_origin(req) || httpd_req_get_hdr_value_str(req, "Cookie", cookie, sizeof(cookie)) != ESP_OK) return NULL;
    const char *at = cookie;
    while (*at) {
        while (*at == ' ' || *at == ';') ++at;
        const char *end = strchr(at, ';');
        size_t length = end ? (size_t)(end - at) : strlen(at);
        if (length == 4 + TOKEN_HEX_LEN && memcmp(at, "sid=", 4) == 0) {
            memcpy(token, at + 4, TOKEN_HEX_LEN);
            break;
        }
        if (!end) break;
        at = end + 1;
    }
    if (!token[0]) return NULL;
    int64_t now = esp_timer_get_time();
    for (size_t i = 0; i < SESSION_COUNT; ++i) {
        session_t *session = &sessions[i];
        if (session->expires <= now || !equal_secret(session->token, token, TOKEN_HEX_LEN)) continue;
        if (mutating && (httpd_req_get_hdr_value_str(req, "X-CSRF-Token", csrf, sizeof(csrf)) != ESP_OK ||
                         strlen(csrf) != TOKEN_HEX_LEN || !equal_secret(session->csrf, csrf, TOKEN_HEX_LEN))) return NULL;
        session->expires = now + SESSION_TTL_US;
        return session;
    }
    return NULL;
}

static cJSON *read_json(httpd_req_t *req)
{
    char content_type[80];
    if (httpd_req_get_hdr_value_str(req, "Content-Type", content_type, sizeof(content_type)) != ESP_OK ||
        strncmp(content_type, "application/json", 16) != 0 || !req->content_len || req->content_len > JSON_LIMIT) return NULL;
    char *buffer = malloc(req->content_len + 1);
    if (!buffer) return NULL;
    size_t used = 0;
    while (used < req->content_len && !is_stopping()) {
        int n = httpd_req_recv(req, buffer + used, req->content_len - used);
        if (n <= 0) { free(buffer); return NULL; }
        used += n;
    }
    buffer[used] = 0;
    /* cJSON stores NUL-terminated strings. Do not allow embedded NUL aliases. */
    if (used != req->content_len || memchr(buffer, 0, used) || strstr(buffer, "\\u0000")) { free(buffer); return NULL; }
    const char *end = NULL;
    cJSON *object = cJSON_ParseWithLengthOpts(buffer, used + 1, &end, true);
    free(buffer);
    if (!cJSON_IsObject(object)) { cJSON_Delete(object); return NULL; }
    return object;
}

static const char *json_string(cJSON *object, const char *key)
{
    cJSON *value = cJSON_GetObjectItemCaseSensitive(object, key);
    return cJSON_IsString(value) ? value->valuestring : NULL;
}

static bool query_value(httpd_req_t *req, const char *key, char *out, size_t out_size)
{
    size_t length = httpd_req_get_url_query_len(req);
    if (!length || length > CONFIG_HTTPD_MAX_URI_LEN) return false;
    char *query = malloc(length + 1);
    char *encoded = malloc(length + 1);
    if (!query || !encoded) { free(query); free(encoded); return false; }
    bool good = httpd_req_get_url_query_str(req, query, length + 1) == ESP_OK &&
                httpd_query_key_value(query, key, encoded, length + 1) == ESP_OK &&
                web_url_decode(encoded, out, out_size);
    free(encoded);
    free(query);
    return good;
}

static bool full_path(const char *relative, char out[FULL_PATH_SIZE])
{
    if (!web_valid_path(relative, READER_PATH_MAX)) return false;
    int n = snprintf(out, FULL_PATH_SIZE, "%s%s", READER_MOUNT, relative);
    return n > 0 && n < FULL_PATH_SIZE;
}

static bool query_path(httpd_req_t *req, char relative[READER_PATH_MAX], char full[FULL_PATH_SIZE])
{
    return query_value(req, "path", relative, READER_PATH_MAX) && full_path(relative, full);
}

static bool fatfs_io_error(FRESULT result)
{
    return result == FR_DISK_ERR || result == FR_INT_ERR || result == FR_NOT_READY ||
           result == FR_INVALID_DRIVE || result == FR_NOT_ENABLED;
}

static bool fatfs_path(const char *relative, char path[FAT_PATH_SIZE])
{
    int drive = storage_fatfs_drive();
    if (drive < 0) return false;
    int length = snprintf(path, FAT_PATH_SIZE, "%d:%s", drive, relative);
    return length > 0 && length < FAT_PATH_SIZE;
}

static esp_err_t login_handler(httpd_req_t *req)
{
    if (!same_origin(req)) return failure(req, "403 Forbidden", "不允许跨站请求");
    if (esp_timer_get_time() < login_allowed_at) return failure(req, "429 Too Many Requests", "尝试过于频繁，请稍后重试");
    cJSON *body = read_json(req);
    const char *password = body ? json_string(body, "password") : NULL;
    reader_settings_t settings;
    settings_get(&settings);
    bool valid = password && strlen(password) == strlen(settings.device_password) &&
                 equal_secret(password, settings.device_password, strlen(settings.device_password));
    memset(&settings, 0, sizeof(settings));
    cJSON_Delete(body);
    if (!valid) {
        ++bad_logins;
        login_allowed_at = esp_timer_get_time() + (bad_logins >= 5 ? 10000000 : 1000000);
        return failure(req, "401 Unauthorized", "设备密码不正确");
    }
    bad_logins = 0;
    session_t *session = &sessions[0];
    for (size_t i = 1; i < SESSION_COUNT; ++i) if (sessions[i].expires < session->expires) session = &sessions[i];
    random_token(session->token);
    random_token(session->csrf);
    session->expires = esp_timer_get_time() + SESSION_TTL_US;
    char cookie[180];
    snprintf(cookie, sizeof(cookie), "sid=%s; Path=/; HttpOnly; SameSite=Strict; Max-Age=28800", session->token);
    httpd_resp_set_hdr(req, "Set-Cookie", cookie);
    cJSON *object = cJSON_CreateObject();
    cJSON_AddStringToObject(object, "csrf", session->csrf);
    return json_response(req, object);
}

static esp_err_t status_handler(httpd_req_t *req)
{
    reader_status_t status;
    app_get_status(&status);
    const char *modes[] = {"usb", "wifi", "wait_eject", "switching"};
    cJSON *object = cJSON_CreateObject();
    cJSON_AddStringToObject(object, "version", READER_VERSION);
    cJSON_AddStringToObject(object, "mode", status.storage.mode <= READER_SWITCHING ? modes[status.storage.mode] : "unknown");
    cJSON_AddStringToObject(object, "message", status.message);
    cJSON_AddStringToObject(object, "card_state", status.storage.card_state);
    cJSON_AddStringToObject(object, "filesystem", status.storage.filesystem);
    cJSON_AddBoolToObject(object, "card_present", status.storage.card_present);
    cJSON_AddBoolToObject(object, "fs_mounted", status.storage.fs_mounted);
    cJSON_AddBoolToObject(object, "smb_ready", reader_smb_ready());
    cJSON_AddBoolToObject(object, "smb_enabled", status.smb_enabled);
    cJSON_AddNumberToObject(object, "display_level", status.display_level);
    cJSON_AddNumberToObject(object, "display_contrast", status.display_contrast);
    cJSON_AddBoolToObject(object, "display_ready", status.display_ready);
    cJSON_AddBoolToObject(object, "display_on", status.display_on);
    cJSON_AddNumberToObject(object, "display_error", status.display_error);
    reader_smb_config_t smb; settings_get_smb(&smb);
    cJSON_AddStringToObject(object, "smb_share", smb.share_name);
    cJSON_AddStringToObject(object, "smb_directory", smb.directory);
    cJSON_AddStringToObject(object, "smb_user", "esp32");
    cJSON_AddBoolToObject(object, "usb_configured", status.storage.usb_configured);
    cJSON_AddBoolToObject(object, "usb_suspended", status.storage.usb_suspended);
    cJSON_AddBoolToObject(object, "busy", status.storage.busy);
    cJSON_AddBoolToObject(object, "awaiting_eject", status.storage.awaiting_eject);
    cJSON_AddNumberToObject(object, "file_leases", status.storage.file_leases);
    cJSON_AddBoolToObject(object, "ota_active", status.storage.ota_active);
    cJSON_AddBoolToObject(object, "adapter_mode", status.adapter_mode);
    cJSON_AddNumberToObject(object, "capacity", (double)status.storage.capacity_bytes);
    cJSON_AddNumberToObject(object, "free", (double)status.storage.free_bytes);
    cJSON_AddNumberToObject(object, "uptime", (double)status.uptime_seconds);
    cJSON_AddNumberToObject(object, "ota_progress", status.ota_progress);
    cJSON_AddStringToObject(object, "ssid", status.network.ssid);
    cJSON_AddStringToObject(object, "ip", status.network.ip);
    cJSON_AddStringToObject(object, "ap_ssid", status.network.ap_ssid);
    cJSON_AddStringToObject(object, "ap_ip", status.network.ap_ip);
    cJSON_AddBoolToObject(object, "ap_active", status.network.ap_active);
    cJSON_AddBoolToObject(object, "sta_connected", status.network.sta_connected);
    cJSON_AddNumberToObject(object, "ap_clients", status.network.ap_clients);
    cJSON_AddNumberToObject(object, "rssi_dbm", status.network.rssi_dbm);
    cJSON_AddNumberToObject(object, "wifi_test", status.network.wifi_test);
    /* A finished test result is shown by the page once, then cleared. */
    if (status.network.wifi_test > 1) network_clear_wifi_test();
    cJSON_AddNumberToObject(object, "usb_read_bps", status.usb_read_bps);
    cJSON_AddNumberToObject(object, "usb_write_bps", status.usb_write_bps);
    cJSON_AddNumberToObject(object, "wifi_rx_bps", status.wifi_rx_bps);
    cJSON_AddNumberToObject(object, "wifi_tx_bps", status.wifi_tx_bps);
    return json_response(req, object);
}

static esp_err_t wifi_scan_handler(httpd_req_t *req)
{
    wifi_scan_item_t networks[20];
    size_t count = 0;
    esp_err_t result = network_scan(networks, sizeof(networks) / sizeof(networks[0]), &count);
    if (result == ESP_ERR_INVALID_STATE)
        return failure(req, "409 Conflict", "请先切换到无线模式后再扫描 Wi-Fi");
    if (result != ESP_OK)
        return failure(req, "503 Service Unavailable", "扫描失败，请稍后再试");
    cJSON *object = cJSON_CreateObject();
    cJSON_AddBoolToObject(object, "ok", true);
    cJSON *array = cJSON_AddArrayToObject(object, "networks");
    for (size_t i = 0; i < count; ++i) {
        cJSON *item = cJSON_CreateObject();
        cJSON_AddStringToObject(item, "ssid", networks[i].ssid);
        cJSON_AddNumberToObject(item, "rssi", networks[i].rssi);
        cJSON_AddNumberToObject(item, "channel", networks[i].channel);
        cJSON_AddBoolToObject(item, "secure", networks[i].secure);
        cJSON_AddItemToArray(array, item);
    }
    return json_response(req, object);
}

static esp_err_t config_handler(httpd_req_t *req)
{
    reader_settings_t settings;
    settings_get(&settings);
    display_config_t *d = &settings.display;
    cJSON *object = cJSON_CreateObject(), *display = cJSON_AddObjectToObject(object, "display");
    cJSON_AddStringToObject(object, "wifi_ssid", settings.wifi_ssid);
    reader_smb_config_t smb; settings_get_smb(&smb);
    cJSON *sharing = cJSON_AddObjectToObject(object, "smb");
    cJSON_AddStringToObject(sharing, "share_name", smb.share_name);
    cJSON_AddStringToObject(sharing, "directory", smb.directory);
    cJSON_AddNumberToObject(display, "rotation", d->rotation);
    cJSON_AddNumberToObject(display, "brightness", d->brightness);
    cJSON_AddBoolToObject(display, "mirror_x", d->mirror_x);
    cJSON_AddBoolToObject(display, "mirror_y", d->mirror_y);
    cJSON_AddBoolToObject(display, "invert", d->invert);
    cJSON_AddBoolToObject(display, "calibrated", d->calibrated);
    memset(&settings, 0, sizeof(settings));
    return json_response(req, object);
}

static esp_err_t files_handler(httpd_req_t *req)
{
    char relative[READER_PATH_MAX], path[FULL_PATH_SIZE], number[16];
    if (!query_path(req, relative, path)) return failure(req, "400 Bad Request", "目录路径无效");
    unsigned offset = 0;
    if (query_value(req, "offset", number, sizeof(number))) {
        char *end;
        unsigned long parsed = strtoul(number, &end, 10);
        if (*end || parsed > 1000000) return failure(req, "400 Bad Request", "分页参数无效");
        offset = parsed;
    }
    if (storage_acquire() != ESP_OK) return failure(req, "409 Conflict", "TF 卡未由无线文件服务挂载");
    char fat_path[FAT_PATH_SIZE];
    if (!fatfs_path(relative, fat_path)) {
        storage_release(false);
        return failure(req, "409 Conflict", "TF 卡未挂载");
    }
    /* Read the directory through FatFs directly so file sizes keep all 64 bits
     * on exFAT; the VFS stat() path is limited to a signed 32-bit off_t. */
    FF_DIR directory;
    FRESULT opened = f_opendir(&directory, fat_path);
    if (opened != FR_OK) {
        bool io_error = fatfs_io_error(opened);
        storage_release(io_error);
        return failure(req, io_error ? "500 Internal Server Error" : "404 Not Found",
                       io_error ? "目录读取失败" : "无法打开目录");
    }
    cJSON *object = cJSON_CreateObject(), *entries = cJSON_AddArrayToObject(object, "entries");
    cJSON_AddStringToObject(object, "path", relative);
    unsigned seen = 0, included = 0;
    bool more = false, io_error = false;
    FILINFO info;
    FRESULT read = FR_OK;
    while (!is_stopping()) {
        read = f_readdir(&directory, &info);
        if (read != FR_OK || info.fname[0] == 0) break;
        if (strcmp(info.fname, ".") == 0 || strcmp(info.fname, "..") == 0) continue;
        if (seen++ < offset) continue;
        if (included == 100) { more = true; break; }
        cJSON *item = cJSON_CreateObject();
        cJSON_AddStringToObject(item, "name", info.fname);
        cJSON_AddBoolToObject(item, "directory", (info.fattrib & AM_DIR) != 0);
        cJSON_AddNumberToObject(item, "size", (double)info.fsize);
        cJSON_AddNumberToObject(item, "modified", 0);
        cJSON_AddItemToArray(entries, item);
        ++included;
    }
    if (read != FR_OK) io_error = true;
    if (f_closedir(&directory) != FR_OK) io_error = true;
    storage_release(io_error);
    if (io_error || is_stopping()) { cJSON_Delete(object); return failure(req, "503 Service Unavailable", "目录读取中断，请重新扫描卡"); }
    cJSON_AddNumberToObject(object, "next_offset", more ? (double)(seen - 1) : -1);
    return json_response(req, object);
}

typedef struct {
    uint64_t start, end;
} byte_range_t;

typedef enum { RANGE_NONE, RANGE_OK, RANGE_UNSATISFIABLE } range_result_t;

static bool digits_only(const char *first, const char *last)
{
    if (first >= last) return false;
    for (const char *p = first; p < last; ++p) {
        if (*p < '0' || *p > '9') return false;
    }
    return true;
}

/* Parse a single "bytes=" range. Multiple ranges are deliberately ignored
 * (the server may send the full representation), per RFC 9110. */
static range_result_t parse_byte_range(const char *value, uint64_t size, byte_range_t *range)
{
    if (!value || strncmp(value, "bytes=", 6) != 0) return RANGE_NONE;
    const char *spec = value + 6;
    if (strchr(spec, ',')) return RANGE_NONE;
    const char *dash = strchr(spec, '-');
    if (!dash) return RANGE_NONE;
    char *tail = NULL;
    uint64_t start, end;
    if (dash == spec) {
        if (!digits_only(dash + 1, value + strlen(value))) return RANGE_NONE;
        errno = 0;
        unsigned long long suffix = strtoull(dash + 1, &tail, 10);
        if (errno || !tail || *tail || suffix == 0) return RANGE_UNSATISFIABLE;
        if (size == 0) return RANGE_UNSATISFIABLE;
        start = (uint64_t)suffix >= size ? 0 : size - (uint64_t)suffix;
        end = size - 1;
    } else {
        if (!digits_only(spec, dash)) return RANGE_NONE;
        errno = 0;
        unsigned long long first = strtoull(spec, &tail, 10);
        if (errno == ERANGE) return RANGE_UNSATISFIABLE;
        if (errno || tail != dash) return RANGE_NONE;
        start = (uint64_t)first;
        if (start >= size) return RANGE_UNSATISFIABLE;
        end = size - 1;
        if (dash[1]) {
            if (!digits_only(dash + 1, value + strlen(value))) return RANGE_NONE;
            errno = 0;
            unsigned long long last = strtoull(dash + 1, &tail, 10);
            if (errno || !tail || *tail) return RANGE_NONE;
            if ((uint64_t)last < start) return RANGE_UNSATISFIABLE;
            if ((uint64_t)last < end) end = (uint64_t)last;
        }
    }
    range->start = start;
    range->end = end;
    return RANGE_OK;
}

static esp_err_t send_raw(httpd_req_t *req, const char *data, size_t length)
{
    size_t sent = 0;
    while (sent < length) {
        int written = httpd_send(req, data + sent, length - sent);
        if (written <= 0) return ESP_FAIL;
        sent += (size_t)written;
    }
    return ESP_OK;
}

/* Stream a file with a 64-bit offset and byte-range support. FatFs' FIL is
 * used directly because the VFS off_t is 32-bit on this target, which would
 * truncate files above 4 GiB. FatFs is configured re-entrant, so this is safe
 * alongside VFS users holding their own leases. */
static esp_err_t download_handler(httpd_req_t *req)
{
    char relative[READER_PATH_MAX], path[FULL_PATH_SIZE], fat_path[FAT_PATH_SIZE];
    if (!query_path(req, relative, path) || strcmp(relative, "/") == 0) return failure(req, "400 Bad Request", "文件路径无效");
    if (storage_acquire() != ESP_OK) return failure(req, "409 Conflict", "TF 卡未挂载");
    if (!fatfs_path(relative, fat_path)) {
        storage_release(false);
        return failure(req, "409 Conflict", "TF 卡未挂载");
    }

    /* f_stat and f_open are used instead of stat()/fopen() because the VFS
     * off_t is 32-bit on this target while FatFs sizes are 64-bit on exFAT. */
    FIL file;
    FILINFO info;
    FRESULT fr = f_stat(fat_path, &info);
    if (fr == FR_OK && (info.fattrib & AM_DIR)) fr = FR_NO_FILE;
    if (fr == FR_OK) fr = f_open(&file, fat_path, FA_READ | FA_OPEN_EXISTING);
    if (fr != FR_OK) {
        bool io_error = fatfs_io_error(fr);
        storage_release(io_error);
        return failure(req, io_error ? "500 Internal Server Error" : "404 Not Found",
                       io_error ? "TF 卡读取失败" : "文件不存在或无法读取");
    }

    uint64_t size = (uint64_t)f_size(&file);
    char etag[48];
    snprintf(etag, sizeof(etag), "\"%04X%04X-%016" PRIX64 "\"",
             (unsigned)info.fdate, (unsigned)info.ftime, size);

    byte_range_t range = {0};
    range_result_t parsed = RANGE_NONE;
    char value[64];
    if (httpd_req_get_hdr_value_str(req, "Range", value, sizeof(value)) == ESP_OK) {
        parsed = parse_byte_range(value, size, &range);
        if (parsed == RANGE_OK) {
            /* Reject a range when If-Range names a different entity. */
            char if_range[sizeof(etag)];
            if (httpd_req_get_hdr_value_str(req, "If-Range", if_range, sizeof(if_range)) == ESP_OK &&
                strcmp(if_range, etag) != 0) parsed = RANGE_NONE;
        }
    }
    if (parsed == RANGE_UNSATISFIABLE) {
        bool close_error = f_close(&file) != FR_OK;
        storage_release(close_error);
        char content_range[64];
        snprintf(content_range, sizeof(content_range), "bytes */%" PRIu64, size);
        httpd_resp_set_hdr(req, "Content-Range", content_range);
        return failure(req, "416 Range Not Satisfiable", "请求范围无效");
    }

    bool partial = parsed == RANGE_OK;
    uint64_t start = partial ? range.start : 0;
    uint64_t end = partial ? range.end : (size ? size - 1 : 0);
    uint64_t count = size ? end - start + 1 : 0;

    uint8_t *buffer = count ? malloc(IO_BUFFER_SIZE) : NULL;
    if (count && !buffer) {
        f_close(&file);
        storage_release(false);
        return failure(req, "503 Service Unavailable", "内存不足");
    }

    const unsigned char *name = (const unsigned char *)strrchr(relative, '/') + 1;
    char disposition[READER_PATH_MAX * 3 + 80];
    size_t at = snprintf(disposition, sizeof(disposition), "attachment; filename=\"download\"; filename*=UTF-8''");
    while (*name && at + 4 < sizeof(disposition)) {
        at += snprintf(disposition + at, sizeof(disposition) - at, "%%%02X", *name++);
    }

    char content_range[96] = "";
    if (partial) {
        snprintf(content_range, sizeof(content_range),
                 "Content-Range: bytes %" PRIu64 "-%" PRIu64 "/%" PRIu64 "\r\n", start, end, size);
    }
    char header[READER_PATH_MAX * 3 + 768];
    int header_length = snprintf(header, sizeof(header),
        "HTTP/1.1 %s\r\n"
        "Content-Type: application/octet-stream\r\n"
        "Content-Length: %" PRIu64 "\r\n"
        "%s"
        "Accept-Ranges: bytes\r\n"
        "ETag: %s\r\n"
        "Content-Disposition: %s\r\n"
        "Cache-Control: no-store\r\n"
        "X-Content-Type-Options: nosniff\r\n"
        "X-Frame-Options: DENY\r\n"
        "Referrer-Policy: no-referrer\r\n"
        "Connection: close\r\n"
        "\r\n",
        partial ? "206 Partial Content" : "200 OK", count, content_range, etag, disposition);
    if (header_length <= 0 || header_length >= (int)sizeof(header)) {
        free(buffer);
        f_close(&file);
        storage_release(false);
        return failure(req, "500 Internal Server Error", "响应头过长");
    }

    if (start && f_lseek(&file, (FSIZE_t)start) != FR_OK) {
        free(buffer);
        f_close(&file);
        storage_release(true);
        return failure(req, "500 Internal Server Error", "文件定位失败");
    }

    app_set_message(partial ? "Serving partial file" : "Downloading file");
    bool io_error = false;
    esp_err_t result = send_raw(req, header, (size_t)header_length);
    uint64_t left = count;
    while (result == ESP_OK && left && !is_stopping()) {
        UINT wanted = (UINT)(left > IO_BUFFER_SIZE ? IO_BUFFER_SIZE : left);
        UINT got = 0;
        FRESULT read = f_read(&file, buffer, wanted, &got);
        if (read != FR_OK || got == 0) {
            io_error = read != FR_OK;
            result = ESP_FAIL;
            break;
        }
        result = send_raw(req, (const char *)buffer, got);
        if (result != ESP_OK) break;
        traffic_record_wifi_tx(got);
        left -= got;
    }
    free(buffer);
    if (f_close(&file) != FR_OK) io_error = true;
    storage_release(io_error);
    bool complete = result == ESP_OK && left == 0 && !io_error && !is_stopping();
    app_set_message(complete ? "Download complete" : "Download interrupted");
    /* The raw response used its own Content-Length framing, so close the
     * session as announced by "Connection: close" instead of keep-alive. */
    return ESP_FAIL;
}

static bool temporary_path(const char *path, const char *suffix, char temporary[FULL_PATH_SIZE])
{
    const char *slash = strrchr(path, '/');
    if (!slash) return false;
    size_t parent = (size_t)(slash - path + 1);
    int length = snprintf(temporary, FULL_PATH_SIZE, "%.*s.tfreader-%08" PRIx32 "-%08" PRIx32 ".%s",
                          (int)parent, path, esp_random(), esp_random(), suffix);
    return length > 0 && length < FULL_PATH_SIZE;
}

static esp_err_t upload_handler(httpd_req_t *req)
{
    char relative[READER_PATH_MAX], path[FULL_PATH_SIZE], temporary[FULL_PATH_SIZE], backup[FULL_PATH_SIZE], overwrite_value[8];
    if (!query_path(req, relative, path) || strcmp(relative, "/") == 0 || !temporary_path(path, "part", temporary))
        return failure(req, "400 Bad Request", "文件路径无效或过长");
    if (!web_valid_upload_length((uint64_t)req->content_len)) return failure(req, "413 Content Too Large", "FAT32 单文件最多 4 GiB 减 1 字节");
    bool overwrite = query_value(req, "overwrite", overwrite_value, sizeof(overwrite_value)) && strcmp(overwrite_value, "1") == 0;
    if (storage_acquire() != ESP_OK) return failure(req, "409 Conflict", "TF 卡未挂载");
    struct stat existing;
    bool exists = stat(path, &existing) == 0;
    if (exists && (!overwrite || !S_ISREG(existing.st_mode))) {
        storage_release(false);
        return failure(req, "409 Conflict", "目标已存在，需要明确确认覆盖文件");
    }
    /* Query synchronously under this lease; cached status updates are asynchronous. */
    uint64_t total_bytes = 0, free_bytes = 0;
    if (esp_vfs_fat_info(READER_MOUNT, &total_bytes, &free_bytes) != ESP_OK) {
        storage_release(errno == EIO || errno == ENODEV);
        return failure(req, "503 Service Unavailable", "无法读取卡剩余空间，请重新扫描");
    }
    if ((uint64_t)req->content_len + 4096 > free_bytes) {
        storage_release(false);
        return failure(req, "507 Insufficient Storage", "TF 卡空间不足（覆盖也需临时文件空间）");
    }
    int fd = open(temporary, O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0) { storage_release(errno == EIO); return failure(req, "500 Internal Server Error", "无法创建临时文件"); }
    uint8_t *buffer = malloc(IO_BUFFER_SIZE);
    if (!buffer) { close(fd); unlink(temporary); storage_release(false); return failure(req, "503 Service Unavailable", "内存不足"); }
    size_t received = 0;
    bool io_error = false, physical_error = false, interrupted = false;
    app_set_message("Uploading file");
    while (received < req->content_len && !is_stopping()) {
        size_t wanted = req->content_len - received;
        if (wanted > IO_BUFFER_SIZE) wanted = IO_BUFFER_SIZE;
        int count = httpd_req_recv(req, (char *)buffer, wanted);
        if (count <= 0) { interrupted = true; break; }
        traffic_record_wifi_rx(count);
        size_t written = 0;
        while (written < (size_t)count) {
            ssize_t n = write(fd, buffer + written, (size_t)count - written);
            if (n <= 0) { physical_error |= errno == EIO || errno == ENODEV; io_error = true; break; }
            written += n;
        }
        if (io_error) break;
        received += count;
    }
    free(buffer);
    interrupted |= received != req->content_len || is_stopping();
    const char *backup_path = exists && temporary_path(path, "bak", backup) ? backup : NULL;
    file_commit_result_t committed = file_commit_upload(fd, temporary, path, backup_path,
                                                       exists, !interrupted, io_error);
    physical_error |= committed.physical_error;
    io_error |= !committed.success;
    if (committed.backup_retained) ESP_LOGW(TAG, "Old file preserved at %s", backup_path);
    storage_refresh_capacity();
    storage_release(physical_error);
    app_set_message(io_error || interrupted ? "Upload interrupted" : "Upload complete");
    if (io_error || interrupted) return failure(req, "500 Internal Server Error", "上传未完成；原文件保留，断电遗留的 .tfreader 文件可检查后删除");
    return ok(req, "上传完成");
}

static esp_err_t file_mutation_handler(httpd_req_t *req)
{
    cJSON *body = read_json(req);
    const char *relative = body ? json_string(body, "path") : NULL;
    char path[FULL_PATH_SIZE], destination[FULL_PATH_SIZE];
    bool rename_request = strncmp(req->uri, "/api/rename", 11) == 0;
    if (rename_request) relative = body ? json_string(body, "from") : NULL;
    const char *to = body ? json_string(body, "to") : NULL;
    if (!relative || !full_path(relative, path) || strcmp(relative, "/") == 0 ||
        (rename_request && (!to || !full_path(to, destination) || strcmp(to, "/") == 0))) {
        cJSON_Delete(body);
        return failure(req, "400 Bad Request", "路径无效，根目录不可修改");
    }
    if (storage_acquire() != ESP_OK) { cJSON_Delete(body); return failure(req, "409 Conflict", "TF 卡未挂载"); }
    struct stat st;
    int result = -1;
    const char *message = "文件操作失败";
    if (rename_request) {
        if (strcasecmp(path, destination) == 0) message = "新名称与原名称相同";
        else if (stat(destination, &st) == 0) message = "目标已存在，不覆盖";
        else result = rename(path, destination);
    } else if (strncmp(req->uri, "/api/mkdir", 10) == 0) {
        result = mkdir(path, 0700);
        message = "创建目录失败，可能已存在";
    } else {
        if (stat(path, &st) == 0) result = S_ISDIR(st.st_mode) ? rmdir(path) : unlink(path);
        message = "删除失败；只允许删除文件或空目录";
    }
    bool io_error = result != 0 && errno == EIO;
    cJSON_Delete(body);
    storage_refresh_capacity();
    storage_release(io_error);
    return result == 0 ? ok(req, "操作完成") : failure(req, "409 Conflict", message);
}

static esp_err_t ota_handler(httpd_req_t *req)
{
    const esp_partition_t *partition = esp_ota_get_next_update_partition(NULL);
    if (!partition || req->content_len < 288 || req->content_len > partition->size)
        return failure(req, "400 Bad Request", "请选择 OTA 应用镜像；长度不符合分区要求");
    if (storage_begin_ota(2000) != ESP_OK) return failure(req, "409 Conflict", "需处于无线模式，且没有文件操作或模式切换");
    uint8_t *buffer = malloc(IO_BUFFER_SIZE);
    if (!buffer) { storage_end_ota(); return failure(req, "503 Service Unavailable", "内存不足"); }
    esp_ota_handle_t handle = 0;
    bool begun = false;
    esp_err_t result = ESP_OK;
    size_t received = 0;
    /* Accumulate a complete header even if TCP splits it into short reads. */
    while (received < 288 && !is_stopping()) {
        int n = httpd_req_recv(req, (char *)buffer + received, 288 - received);
        if (n <= 0) { result = ESP_FAIL; break; }
        traffic_record_wifi_rx(n);
        received += n;
    }
    if (result == ESP_OK && !web_valid_image_prefix(buffer, received, READER_PROJECT)) result = ESP_ERR_INVALID_ARG;
    if (result == ESP_OK && !is_stopping()) {
        result = esp_ota_begin(partition, req->content_len, &handle);
        begun = result == ESP_OK;
    }
    if (begun) result = esp_ota_write(handle, buffer, received);
    app_set_ota_progress(0);
    app_set_message("Firmware upload");
    while (result == ESP_OK && received < req->content_len && !is_stopping()) {
        size_t wanted = req->content_len - received;
        if (wanted > IO_BUFFER_SIZE) wanted = IO_BUFFER_SIZE;
        int count = httpd_req_recv(req, (char *)buffer, wanted);
        if (count <= 0) { result = ESP_FAIL; break; }
        traffic_record_wifi_rx(count);
        result = esp_ota_write(handle, buffer, count);
        received += count;
        app_set_ota_progress((int)(((uint64_t)received * 99) / req->content_len));
    }
    free(buffer);
    if (is_stopping() || received != req->content_len) result = ESP_FAIL;
    if (result == ESP_OK && begun) {
        result = esp_ota_end(handle); /* Full chip/revision/segment/checksum/hash validation. */
        begun = false; /* The handle is consumed even when validation fails. */
    }
    if (begun) esp_ota_abort(handle);
    if (result == ESP_OK) result = esp_ota_set_boot_partition(partition);
    if (result != ESP_OK) {
        storage_end_ota();
        app_set_ota_progress(-1);
        app_set_message("Firmware rejected; previous app kept");
        ESP_LOGW(TAG, "OTA failed: %s", esp_err_to_name(result));
        return failure(req, "400 Bad Request", "升级中断或镜像验证失败，保留当前启动固件");
    }
    /* Do not release the OTA gate before reboot: USB must not regain the card. */
    reboot_pending = true;
    app_set_ota_progress(100);
    app_set_message("Firmware verified; restarting");
    return ok(req, "镜像验证通过，即将重启；重启后默认进入 USB 模式");
}

static void worker_task(void *arg)
{
    (void)arg;
    for (;;) {
        work_t work;
        if (xQueueReceive(work_queue, &work, portMAX_DELAY) != pdTRUE) continue;
        esp_err_t result = work.function(work.request);
        int socket = httpd_req_to_sockfd(work.request);
        httpd_handle_t handle = work.request->handle;
        esp_err_t completed = httpd_req_async_handler_complete(work.request);
        if (completed != ESP_OK) ESP_LOGE(TAG, "async completion: %s", esp_err_to_name(completed));
        if (result != ESP_OK && socket >= 0) httpd_sess_trigger_close(handle, socket);
        portENTER_CRITICAL(&worker_lock);
        worker_socket = -1;
        portEXIT_CRITICAL(&worker_lock);
        xSemaphoreGive(worker_free);
        if (reboot_pending) {
            vTaskDelay(pdMS_TO_TICKS(1000));
            esp_restart();
        }
    }
}

static esp_err_t queue_request(httpd_req_t *req, request_fn_t function)
{
    if (is_stopping() || xSemaphoreTake(worker_free, 0) != pdTRUE) return failure(req, "409 Conflict", "另一个文件操作或升级正在进行，请完成后重试");
    httpd_req_t *copy = NULL;
    esp_err_t result = httpd_req_async_handler_begin(req, &copy);
    if (result != ESP_OK) { xSemaphoreGive(worker_free); return failure(req, "503 Service Unavailable", "请求资源不足"); }
    portENTER_CRITICAL(&worker_lock);
    worker_socket = httpd_req_to_sockfd(copy);
    portEXIT_CRITICAL(&worker_lock);
    work_t work = {.request = copy, .function = function};
    if (xQueueSend(work_queue, &work, 0) != pdTRUE) {
        httpd_req_async_handler_complete(copy);
        portENTER_CRITICAL(&worker_lock);
        worker_socket = -1;
        portEXIT_CRITICAL(&worker_lock);
        xSemaphoreGive(worker_free);
        return failure(req, "503 Service Unavailable", "请求队列已满");
    }
    return ESP_OK;
}

static bool route_is(httpd_req_t *req, const char *path)
{
    size_t length = strlen(path);
    return strncmp(req->uri, path, length) == 0 && (req->uri[length] == 0 || req->uri[length] == '?');
}

static esp_err_t display_handler(httpd_req_t *req, cJSON *body)
{
    reader_settings_t settings;
    settings_get(&settings);
    display_config_t *d = &settings.display;
    const char *ints[] = {"rotation", "brightness"};
    int *values[] = {&d->rotation, &d->brightness};
    for (size_t i = 0; i < 2; ++i) {
        cJSON *value = cJSON_GetObjectItemCaseSensitive(body, ints[i]);
        if (!cJSON_IsNumber(value) || value->valuedouble != value->valueint) return failure(req, "400 Bad Request", "显示参数需要整数");
        *values[i] = value->valueint;
    }
    const char *booleans[] = {"mirror_x", "mirror_y", "invert"};
    bool *flags[] = {&d->mirror_x, &d->mirror_y, &d->invert};
    for (size_t i = 0; i < 3; ++i) {
        cJSON *value = cJSON_GetObjectItemCaseSensitive(body, booleans[i]);
        if (!cJSON_IsBool(value)) return failure(req, "400 Bad Request", "显示开关参数无效");
        *flags[i] = cJSON_IsTrue(value);
    }
    /* Fixed 128x64 panel: the legacy offsets and colour order are unused. */
    d->x_offset = d->y_offset = 0;
    d->bgr = false;
    esp_err_t result = settings_set_display(d);
    memset(&settings, 0, sizeof(settings));
    if (result != ESP_OK) return failure(req, "400 Bad Request", "显示参数超出范围或保存失败");
    display_reload_config();
    display_set_test_pattern(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(body, "test_pattern")));
    return ok(req, "显示参数已保存");
}

static esp_err_t api_handler(httpd_req_t *req)
{
    bool mutating = req->method != HTTP_GET;
    if (req->method == HTTP_POST && route_is(req, "/api/login")) return login_handler(req);
    session_t *session = authenticate(req, mutating);
    if (!session) return failure(req, "401 Unauthorized", "请登录，或重新登录以刷新会话");
    if (req->method == HTTP_GET) {
        if (route_is(req, "/api/session")) {
            cJSON *object = cJSON_CreateObject();
            cJSON_AddStringToObject(object, "csrf", session->csrf);
            return json_response(req, object);
        }
        if (route_is(req, "/api/status")) return status_handler(req);
        if (route_is(req, "/api/wifi/scan")) return wifi_scan_handler(req);
        if (route_is(req, "/api/config")) return config_handler(req);
        if (route_is(req, "/api/files")) return queue_request(req, files_handler);
        if (route_is(req, "/api/download")) return queue_request(req, download_handler);
        if (route_is(req, "/api/logs")) {
            char *buffer = malloc(12288);
            if (!buffer) return failure(req, "503 Service Unavailable", "内存不足");
            size_t length = diagnostics_read(buffer, 12288);
            response_headers(req);
            httpd_resp_set_type(req, "text/plain; charset=utf-8");
            esp_err_t result = httpd_resp_send(req, buffer, length);
            free(buffer);
            return result;
        }
    }
    if (req->method == HTTP_PUT && route_is(req, "/api/upload")) return queue_request(req, upload_handler);
    if (req->method == HTTP_POST) {
        if (route_is(req, "/api/ota")) return queue_request(req, ota_handler);
        if (route_is(req, "/api/mkdir") || route_is(req, "/api/delete") || route_is(req, "/api/rename")) return queue_request(req, file_mutation_handler);
        if (route_is(req, "/api/logout")) {
            memset(session, 0, sizeof(*session));
            httpd_resp_set_hdr(req, "Set-Cookie", "sid=; Path=/; HttpOnly; SameSite=Strict; Max-Age=0");
            return ok(req, "已退出登录");
        }
        cJSON *body = read_json(req);
        if (!body) return failure(req, "400 Bad Request", "需要有效的 JSON 请求");
        esp_err_t result;
        if (route_is(req, "/api/brightness")) {
            cJSON *value = cJSON_GetObjectItemCaseSensitive(body, "brightness");
            if (!cJSON_IsNumber(value) || value->valuedouble != value->valueint || value->valueint < 0 || value->valueint > 100)
                result = failure(req, "400 Bad Request", "亮度需要为 0–100 整数");
            else {
                reader_settings_t settings; settings_get(&settings);
                settings.display.brightness = value->valueint;
                esp_err_t e = settings_set_display(&settings.display);
                memset(&settings, 0, sizeof(settings));
                result = e == ESP_OK ? ok(req, "亮度已保存并应用") : failure(req, "500 Internal Server Error", "亮度保存失败");
            }
        } else if (route_is(req, "/api/smb/config")) {
            const char *name = json_string(body, "share_name"), *dir = json_string(body, "directory");
            reader_smb_config_t config = {0};
            if (!name || !dir || strlen(name) >= sizeof(config.share_name) || strlen(dir) >= sizeof(config.directory))
                result = failure(req, "400 Bad Request", "共享名称或目录长度无效");
            else {
                strcpy(config.share_name, name); strcpy(config.directory, dir);
                if (!settings_valid_smb(&config)) result = failure(req, "400 Bad Request", "共享名称限英文、数字、横线和下划线；目录必须为有效卡内绝对路径");
                else if (storage_acquire() != ESP_OK) result = failure(req, "409 Conflict", "请先进入无线模式并挂载存储卡");
                else {
                    char full[sizeof(READER_MOUNT) + sizeof(config.directory)];
                    snprintf(full, sizeof(full), "%s%s", READER_MOUNT, config.directory);
                    struct stat info;
                    bool exists = stat(full, &info) == 0 && S_ISDIR(info.st_mode);
                    storage_release(false);
                    if (!exists) result = failure(req, "400 Bad Request", "共享目录不存在或不是文件夹，请先在文件管理中创建");
                    else if (settings_set_smb(&config) != ESP_OK) result = failure(req, "500 Internal Server Error", "共享配置保存失败");
                    else result = ok(req, "共享配置已保存；原 SMB 连接会断开，请使用新路径重新连接");
                }
            }
        } else if (route_is(req, "/api/smb")) {
            cJSON *value = cJSON_GetObjectItemCaseSensitive(body, "enabled");
            if (!cJSON_IsBool(value)) result = failure(req, "400 Bad Request", "需要 enabled 开关");
            else {
                reader_smb_set_enabled(cJSON_IsTrue(value));
                result = ok(req, "共享开关已更新；重启后恢复启用");
            }
        } else if (route_is(req, "/api/password")) {
            const char *old = json_string(body, "current_password");
            const char *next = json_string(body, "new_password");
            reader_settings_t settings; settings_get(&settings);
            bool verified = old && strlen(old) == strlen(settings.device_password) &&
                equal_secret(old, settings.device_password, strlen(settings.device_password));
            memset(&settings, 0, sizeof(settings));
            if (!verified) result = failure(req, "403 Forbidden", "当前密码不正确");
            else if (!settings_valid_password(next)) result = failure(req, "400 Bad Request", "密码需为 8–16 位英文、数字或符号，不含空格");
            else if (settings_set_password(next) != ESP_OK) result = failure(req, "500 Internal Server Error", "密码保存失败");
            else {
                memset(sessions, 0, sizeof(sessions));
                httpd_resp_set_hdr(req, "Set-Cookie", "sid=; Path=/; HttpOnly; SameSite=Strict; Max-Age=0");
                result = ok(req, "密码已保存；请使用新密码重新连接热点并登录，SMB 连接会断开");
                network_reconfigure();
            }
        } else if (route_is(req, "/api/wifi")) {
            const char *ssid = json_string(body, "ssid"), *password = json_string(body, "password");
            if (!ssid || !password || !ssid[0] || strlen(ssid) > 32 || strlen(password) > 63 || (password[0] && strlen(password) < 8))
                result = failure(req, "400 Bad Request", "SSID 最多 32 字节，WPA 密码为 8–63 字节；开放网络密码留空");
            else {
                char ip[16] = {0};
                esp_err_t tested = network_test_wifi(ssid, password, ip, sizeof(ip), 20000);
                if (tested == ESP_OK) {
                    if (settings_set_wifi(ssid, password) != ESP_OK) {
                        result = failure(req, "500 Internal Server Error", "试连成功，但 Wi-Fi 配置保存失败");
                    } else {
                        char message[192];
                        snprintf(message, sizeof(message), "试连成功（IP %s），已保存；设备将使用新网络，热点会关闭", ip);
                        result = ok(req, message);
                        network_reconfigure();
                    }
                } else if (tested == ESP_ERR_INVALID_STATE) {
                    result = failure(req, "409 Conflict", "请先切换到无线模式后再配置 Wi-Fi");
                } else {
                    result = failure(req, "400 Bad Request", "试连失败：密码错误、信号弱或路由器不在范围；未保存，已恢复原网络");
                }
            }
        } else if (route_is(req, "/api/wifi/reset")) {
            result = ok(req, "正在清除路由器配置");
            app_reset_network();
        } else if (route_is(req, "/api/display")) {
            result = display_handler(req, body);
        } else if (route_is(req, "/api/mode")) {
            const char *mode = json_string(body, "mode");
            if (!mode || (strcmp(mode, "usb") && strcmp(mode, "wifi"))) result = failure(req, "400 Bad Request", "模式需要为 usb 或 wifi");
            else result = app_request_mode(!strcmp(mode, "wifi"), false) == ESP_OK ? ok(req, "模式切换已申请；USB 转无线需先在电脑安全弹出") : failure(req, "409 Conflict", "暂时无法切换模式");
        } else if (route_is(req, "/api/eject")) {
            result = storage_request_eject() == ESP_OK ? ok(req, "已申请安全移除，请等待屏幕确认") : failure(req, "409 Conflict", "当前无法安全移除");
        } else if (route_is(req, "/api/rescan")) {
            result = storage_request_rescan() == ESP_OK ? ok(req, "正在重新扫描 TF 卡") : failure(req, "409 Conflict", "当前无法重新扫描");
        } else if (route_is(req, "/api/restart")) {
            result = storage_request_restart() == ESP_OK ? ok(req, "正在准备安全重启") : failure(req, "409 Conflict", "当前不能重启");
        } else result = failure(req, "404 Not Found", "接口不存在");
        cJSON_Delete(body);
        return result;
    }
    return failure(req, "404 Not Found", "接口不存在");
}

static esp_err_t index_handler(httpd_req_t *req)
{
    response_headers(req);
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Content-Security-Policy", "default-src 'self'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; connect-src 'self'; img-src 'self' data:; object-src 'none'; base-uri 'none'; frame-ancestors 'none'");
    size_t length = index_html_end - index_html_start;
    if (length && index_html_start[length - 1] == 0) --length;
    return httpd_resp_send(req, (const char *)index_html_start, length);
}

/* Captive portal probes (Android/iOS/Windows). Redirect to the device UI so
 * phones opening a Wi-Fi network automatically show the management page.
 * Only active while the device AP is up; STA-only clients use the real IP. */
static esp_err_t captive_handler(httpd_req_t *req)
{
    network_status_t net = {0};
    network_get_status(&net);
    if (!net.ap_active) return failure(req, "404 Not Found", "Not found");
    char location[48];
    snprintf(location, sizeof(location), "http://%s/", net.ap_ip[0] ? net.ap_ip : "192.168.4.1");
    response_headers(req);
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", location);
    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    return httpd_resp_send(req, "SmartDisk", HTTPD_RESP_USE_STRLEN);
}

esp_err_t web_init(void)
{
    if (!work_queue) work_queue = xQueueCreate(1, sizeof(work_t));
    if (!worker_free) {
        worker_free = xSemaphoreCreateBinary();
        if (worker_free) xSemaphoreGive(worker_free);
    }
    if (!work_queue || !worker_free) return ESP_ERR_NO_MEM;
    if (!worker_task_handle && xTaskCreate(worker_task, "web_files", 12288, NULL, 4, &worker_task_handle) != pdPASS) return ESP_ERR_NO_MEM;
    return ESP_OK;
}

esp_err_t web_start(void)
{
    if (server) return ESP_OK;
    esp_err_t initialized = web_init();
    if (initialized != ESP_OK) return initialized;
    portENTER_CRITICAL(&worker_lock);
    stopping = false;
    portEXIT_CRITICAL(&worker_lock);
    memset(sessions, 0, sizeof(sessions));
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.stack_size = 8192;
    config.max_open_sockets = 7;
    config.max_uri_handlers = 12;
    config.max_resp_headers = 8;
    config.lru_purge_enable = true;
    config.recv_wait_timeout = 10;
    config.send_wait_timeout = 10;
    config.uri_match_fn = httpd_uri_match_wildcard;
    esp_err_t result = httpd_start(&server, &config);
    if (result != ESP_OK) { server = NULL; return result; }
    const httpd_uri_t routes[] = {
        {.uri = "/", .method = HTTP_GET, .handler = index_handler},
        {.uri = "/api/*", .method = HTTP_GET, .handler = api_handler},
        {.uri = "/api/*", .method = HTTP_POST, .handler = api_handler},
        {.uri = "/api/*", .method = HTTP_PUT, .handler = api_handler},
        {.uri = "/generate_204", .method = HTTP_GET, .handler = captive_handler},
        {.uri = "/hotspot-detect.html", .method = HTTP_GET, .handler = captive_handler},
        {.uri = "/connecttest.txt", .method = HTTP_GET, .handler = captive_handler},
        {.uri = "/ncsi.txt", .method = HTTP_GET, .handler = captive_handler},
        {.uri = "/redirect", .method = HTTP_GET, .handler = captive_handler},
        {.uri = "/*", .method = HTTP_GET, .handler = captive_handler},
    };
    for (size_t i = 0; i < sizeof(routes) / sizeof(routes[0]); ++i) {
        result = httpd_register_uri_handler(server, &routes[i]);
        if (result != ESP_OK) { httpd_stop(server); server = NULL; return result; }
    }
    ESP_LOGI(TAG, "Authenticated web service ready");
    return ESP_OK;
}

void web_stop(void)
{
    if (!server) return;
    portENTER_CRITICAL(&worker_lock);
    stopping = true;
    int socket = worker_socket;
    portEXIT_CRITICAL(&worker_lock);
    /* Wake a blocked send/recv; the worker remains responsible for all cleanup. */
    if (socket >= 0) shutdown(socket, SHUT_RDWR);
    while (xSemaphoreTake(worker_free, pdMS_TO_TICKS(1000)) != pdTRUE) {
        ESP_LOGD(TAG, "Waiting for file/OTA cleanup");
    }
    httpd_stop(server);
    server = NULL;
    memset(sessions, 0, sizeof(sessions));
    xSemaphoreGive(worker_free);
}
