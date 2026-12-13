#include "reader.h"
#include "board.h"
#include "driver/gpio.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"

#define LOG_SIZE 8192u
static char ring[LOG_SIZE];
static uint32_t write_pos;
static portMUX_TYPE ring_lock = portMUX_INITIALIZER_UNLOCKED;
static QueueHandle_t command_queue;
typedef struct { char text[32]; } console_command_t;

static int capture_log(const char *format, va_list args)
{
    char text[384];
    int wanted = vsnprintf(text, sizeof(text), format, args);
    size_t n = wanted > 0 ? (size_t)wanted : 0;
    if (n >= sizeof(text)) n = sizeof(text) - 1;
    portENTER_CRITICAL(&ring_lock);
    for (size_t i = 0; i < n; i++) ring[(write_pos++) % LOG_SIZE] = text[i];
    portEXIT_CRITICAL(&ring_lock);
    return wanted;
}

size_t diagnostics_read(char *buffer, size_t size)
{
    if (!buffer || !size) return 0;
    portENTER_CRITICAL(&ring_lock);
    size_t n = write_pos < LOG_SIZE ? write_pos : LOG_SIZE;
    if (n >= size) n = size - 1;
    uint32_t start = write_pos - n;
    for (size_t i = 0; i < n; i++) buffer[i] = ring[(start + i) % LOG_SIZE];
    portEXIT_CRITICAL(&ring_lock);
    buffer[n] = 0;
    return n;
}

/* Called only by the CDC RX callback; bounded work, no console/network locks. */
void diagnostics_console_receive(const uint8_t *data, size_t len)
{
    static console_command_t command;
    static size_t used;
    if (!command_queue) return;
    for (size_t i = 0; i < len; i++) {
        if (data[i] == '\n' || data[i] == '\r') {
            if (used) { command.text[used] = 0; xQueueSend(command_queue, &command, 0); }
            used = 0;
        } else if (data[i] >= 32 && data[i] < 127 && used < sizeof(command.text) - 1) {
            command.text[used++] = (char)data[i];
        }
    }
}

static void console_reply(const char *text)
{
    size_t length = strlen(text), sent = 0;
    for (int attempts = 0; sent < length && attempts < 50; attempts++) {
        sent += usb_console_write(text + sent, length - sent);
        if (sent < length) vTaskDelay(pdMS_TO_TICKS(20));
    }
}

static void console_task(void *arg)
{
    (void)arg;
    uint32_t cursor = 0;
    char bytes[256];
    console_command_t command;
    for (;;) {
        if (xQueueReceive(command_queue, &command, 0)) {
            if (!strcmp(command.text, "setup")) {
                reader_settings_t settings;
                network_status_t net;
                settings_get(&settings);
                network_get_status(&net);
                char reply[256];
                snprintf(reply, sizeof(reply), "\r\nAP: %s\r\nDevice/AP password: %s\r\nAP URL: http://192.168.4.1\r\n",
                         net.ap_ssid, settings.device_password);
                /* Deliberately not logged: credentials go only to the physical CDC port. */
                console_reply(reply);
                memset(&settings, 0, sizeof(settings));
                memset(reply, 0, sizeof(reply));
            } else if (!strncmp(command.text, "brightness ", 11)) {
                char *end; long level = strtol(command.text + 11, &end, 10);
                if (end == command.text + 11 || *end || level < 0 || level > 100)
                    console_reply("\r\nUsage: brightness 0..100\r\n");
                else {
                    reader_settings_t settings; settings_get(&settings);
                    settings.display.brightness = (int)level;
                    esp_err_t err = settings_set_display(&settings.display);
                    memset(&settings,0,sizeof(settings));
                    console_reply(err == ESP_OK ? "\r\nBrightness saved; use display to inspect the OLED\r\n" : "\r\nBrightness save failed\r\n");
                }
            } else if (!strcmp(command.text, "display")) {
                reader_status_t status = {0}; display_get_panel_status(&status);
                char reply[192];
                snprintf(reply,sizeof(reply),"\r\nOLED I2C SDA%d SCL%d level=%d contrast=%lu/255 on=%d ready=%d error=%d\r\n",
                    PIN_OLED_SDA,PIN_OLED_SCL,status.display_level,(unsigned long)status.display_contrast,
                    status.display_on,status.display_ready,status.display_error);
                console_reply(reply);
            } else if (!strcmp(command.text, "wifi")) {
                esp_err_t err=app_request_mode(true,false);
                console_reply(err==ESP_OK?"\r\nWiFi requested; safely eject TF disk in Windows if prompted\r\n":"\r\nWiFi request rejected\r\n");
            } else if (!strcmp(command.text, "usb")) {
                esp_err_t err=app_request_mode(false,false);
                console_reply(err==ESP_OK?"\r\nUSB requested; draining network file access\r\n":"\r\nUSB request rejected\r\n");
            } else if (!strcmp(command.text, "status")) {
                reader_status_t status;
                app_get_status(&status);
                char reply[256];
                snprintf(reply, sizeof(reply), "\r\nVersion=%s Mode=%d USB=%d WiFi=%d Card=%s IP=%s Keys(LCR)=%d%d%d\r\n",
                         READER_VERSION,
                         status.storage.mode, status.storage.usb_configured,
                         status.network.enabled, status.storage.card_state, status.network.ip,
                         gpio_get_level(PIN_BUTTON_LEFT), gpio_get_level(PIN_BUTTON_CENTER),
                         gpio_get_level(PIN_BUTTON_RIGHT));
                console_reply(reply);
                snprintf(reply,sizeof(reply),"FS=%s Mounted=%d Leases=%u SMB=%d\r\n",status.storage.filesystem,status.storage.fs_mounted,status.storage.file_leases,reader_smb_ready());
                console_reply(reply);
            } else {
                console_reply("\r\nCommands: help | status | wifi | usb | display | brightness 0..100 | setup (physical access credentials)\r\n");
            }
        }
        portENTER_CRITICAL(&ring_lock);
        uint32_t available = write_pos - cursor;
        if (available > LOG_SIZE) { cursor = write_pos - LOG_SIZE; available = LOG_SIZE; }
        size_t n = available > sizeof(bytes) ? sizeof(bytes) : available;
        for (size_t i = 0; i < n; i++) bytes[i] = ring[(cursor + i) % LOG_SIZE];
        portEXIT_CRITICAL(&ring_lock);
        if (n) cursor += usb_console_write(bytes, n);
        vTaskDelay(pdMS_TO_TICKS(30));
    }
}

void diagnostics_init(void)
{
    command_queue = xQueueCreate(4, sizeof(console_command_t));
    esp_log_set_vprintf(capture_log);
    if (command_queue) xTaskCreate(console_task, "reader_console", 4096, NULL, 2, NULL);
}
