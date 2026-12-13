#include "reader.h"
#include "board.h"
#include "dashboard.h"
#include "contrast_logic.h"
#include "ui_logic.h"
#include "ui_navigation.h"
#include <string.h>
#include "driver/i2c_master.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lvgl.h"

/* 1.3" 128x64 monochrome OLED, SH1106. Panel RAM is 132x64; the visible
 * window starts at column 2. LVGL renders RGB565 into PSRAM and the flush
 * callback thresholds and packs it into the eight 1-bit pages. */
#define PANEL_W UI_PANEL_WIDTH
#define PANEL_H UI_PANEL_HEIGHT
#define FRAME_BYTES (PANEL_W * PANEL_H * 2)
#define PAGES 8
#define PAGE_BYTES 128
#define COLUMN_OFFSET 2
#define I2C_SPEED_HZ 400000
#define RELOAD_BIT 1U
#define PAGE_BIT 2U

static const char *TAG = "display";
static i2c_master_bus_handle_t bus;
static i2c_master_dev_handle_t panel;
static uint8_t *lv_draw_buffer; /* LVGL's 128 x 64 RGB565 canvas in PSRAM. */
static uint8_t *page_buffer;    /* Internal 8 x 128 packed panel RAM. */
static lv_display_t *gui_display;
static TaskHandle_t display_task_handle;
static portMUX_TYPE state_mux = portMUX_INITIALIZER_UNLOCKED;
static bool test_pattern_requested;
static ui_navigation_t navigation;
static display_config_t config;
static int canvas_w, canvas_h;
static int last_contrast = -1;
static int last_invert = -1;
static int last_power = -1;
static unsigned transfer_errors;
static unsigned reinit_wait;
static int panel_level, panel_contrast, panel_error, last_state_error;
static bool panel_on, panel_ready;

void display_get_panel_status(reader_status_t *out) {
    portENTER_CRITICAL(&state_mux);
    out->display_level = panel_level;
    out->display_contrast = (uint32_t)panel_contrast;
    out->display_error = panel_error;
    out->display_ready = panel_ready;
    out->display_on = panel_on;
    portEXIT_CRITICAL(&state_mux);
}

/* One command stream: control byte 0x00 marks every following byte as a
 * command, which the SH1106 accepts back to back. */
static esp_err_t panel_command(const uint8_t *commands, size_t count)
{
    uint8_t buffer[33];
    if (count + 1 > sizeof(buffer)) return ESP_ERR_INVALID_SIZE;
    buffer[0] = 0x00;
    memcpy(buffer + 1, commands, count);
    return i2c_master_transmit(panel, buffer, count + 1, 100);
}

/* Page addressing: SH1106 has no horizontal mode, so every page is addressed
 * again. Data follows one 0x40 control byte. */
static esp_err_t panel_send_page(int page, const uint8_t *data)
{
    uint8_t commands[] = {0x00, (uint8_t)(0xB0 | page),
                          (uint8_t)(0x00 | (COLUMN_OFFSET & 0x0f)),
                          (uint8_t)(0x10 | (COLUMN_OFFSET >> 4))};
    esp_err_t err = i2c_master_transmit(panel, commands, sizeof(commands), 100);
    if (err != ESP_OK) return err;
    uint8_t buffer[1 + PAGE_BYTES];
    buffer[0] = 0x40;
    memcpy(buffer + 1, data, PAGE_BYTES);
    return i2c_master_transmit(panel, buffer, sizeof(buffer), 100);
}

static esp_err_t panel_start(void)
{
    static const uint8_t init[] = {
        0xAE,             /* display off */
        0xD5, 0x80,       /* clock divide / oscillator */
        0xA8, 0x3F,       /* multiplex 64 */
        0xD3, 0x00,       /* display offset 0 */
        0x40,             /* start line 0 */
        0xAD, 0x8B,       /* internal DC-DC on */
        0xA1,             /* segment remap: column 127 -> SEG0 */
        0xC8,             /* COM scan backwards */
        0xDA, 0x12,       /* COM pins: alternative, no remap */
        0x81, 0xCF,       /* contrast */
        0xD9, 0x22,       /* pre-charge */
        0xDB, 0x35,       /* VCOM deselect */
        0xA4,             /* display follows RAM */
        0xA6,             /* normal (not inverted) */
        0x2E,             /* deactivate scrolling */
        0xAF,             /* display on */
    };
    esp_err_t err = panel_command(init, sizeof(init));
    if (err != ESP_OK) return err;
    vTaskDelay(pdMS_TO_TICKS(50));
    memset(page_buffer, 0, PAGES * PAGE_BYTES);
    for (int page = 0; page < PAGES; page++) {
        err = panel_send_page(page, page_buffer + page * PAGE_BYTES);
        if (err != ESP_OK) return err;
    }
    return ESP_OK;
}

static esp_err_t set_contrast(int percent)
{
    int value = (int)contrast_value(percent);
    if (value == last_contrast) return ESP_OK;
    uint8_t commands[] = {0x81, (uint8_t)value};
    esp_err_t err = panel_command(commands, sizeof(commands));
    if (err == ESP_OK) last_contrast = value;
    return err;
}

static esp_err_t set_invert(bool invert)
{
    if ((int)invert == last_invert) return ESP_OK;
    uint8_t command = invert ? 0xA7 : 0xA6;
    esp_err_t err = panel_command(&command, 1);
    if (err == ESP_OK) last_invert = invert;
    return err;
}

static esp_err_t set_power(bool on)
{
    if ((int)on == last_power) return ESP_OK;
    uint8_t command = on ? 0xAF : 0xAE;
    esp_err_t err = panel_command(&command, 1);
    if (err == ESP_OK) last_power = on;
    return err;
}

static esp_err_t apply_config(const display_config_t *next)
{
    if (next->brightness < 0 || next->brightness > 100 ||
        (next->rotation != 0 && next->rotation != 90 &&
         next->rotation != 180 && next->rotation != 270)) return ESP_ERR_INVALID_ARG;
    esp_err_t err = set_invert(next->invert);
    if (err != ESP_OK) return err;
    config = *next;
    canvas_w = ui_canvas_swapped(config.rotation) ? PANEL_H : PANEL_W;
    canvas_h = ui_canvas_swapped(config.rotation) ? PANEL_W : PANEL_H;
    if (gui_display) {
        lv_display_set_resolution(gui_display, canvas_w, canvas_h);
        dashboard_reset();
    }
    return ESP_OK;
}

/* Threshold RGB565 to one bit and rotate/mirror into panel RAM. */
static void pack_frame(const uint8_t *map)
{
    memset(page_buffer, 0, PAGES * PAGE_BYTES);
    const uint16_t *source = (const uint16_t *)map;
    for (int y = 0; y < canvas_h; y++) {
        for (int x = 0; x < canvas_w; x++) {
            uint16_t rgb = source[y * canvas_w + x];
            unsigned r = (rgb >> 11) & 31, g = (rgb >> 5) & 63, b = rgb & 31;
            unsigned luma = ((r << 3) * 77 + (g << 2) * 151 + (b << 3) * 28) >> 8;
            /* Low threshold keeps antialiased CJK strokes on the 1-bit OLED. */
            if (luma < 72) continue;
            int nx, ny;
            if (!ui_native_coordinate(config.rotation, config.mirror_x,
                                      config.mirror_y, x, y, &nx, &ny)) continue;
            page_buffer[(ny >> 3) * PAGE_BYTES + nx] |= (uint8_t)(1u << (ny & 7));
        }
    }
}

static void lv_flush(lv_display_t *display, const lv_area_t *area, uint8_t *map)
{
    (void)area;
    if (panel_ready && panel_on) {
        pack_frame(map);
        esp_err_t err = ESP_OK;
        for (int page = 0; page < PAGES && err == ESP_OK; page++)
            err = panel_send_page(page, page_buffer + page * PAGE_BYTES);
        if (err != ESP_OK) {
            if ((transfer_errors++ % 20) == 0)
                ESP_LOGW(TAG, "OLED page write: %s", esp_err_to_name(err));
            portENTER_CRITICAL(&state_mux);
            panel_ready = false;
            panel_error = err;
            portEXIT_CRITICAL(&state_mux);
        } else {
            transfer_errors = 0;
        }
    }
    lv_display_flush_ready(display);
}

static uint32_t lv_tick(void) { return (uint32_t)(esp_timer_get_time() / 1000); }

/* Contrast follows the requested brightness; USB suspend blanks the panel. */
static void panel_state(const reader_status_t *s, int requested)
{
    int level = contrast_percent(requested);
    bool on = !(s->storage.usb_suspended && !s->adapter_mode);
    int contrast = on ? (int)contrast_value(level) : 0;
    esp_err_t err = ESP_OK;
    if (on) err = set_power(true);
    if (err == ESP_OK && on) err = set_contrast(level);
    if (err == ESP_OK && !on) err = set_power(false);
    portENTER_CRITICAL(&state_mux);
    panel_level = level;
    panel_on = on;
    panel_contrast = contrast;
    panel_error = err;
    if (err != ESP_OK) panel_ready = false;
    portEXIT_CRITICAL(&state_mux);
    if (err != ESP_OK && err != last_state_error)
        ESP_LOGW(TAG, "OLED state on IO%d/IO%d: %s", PIN_OLED_SDA, PIN_OLED_SCL,
                 esp_err_to_name(err));
    last_state_error = err;
}

static void display_task(void *arg)
{
    (void)arg;
    bool reload = false;
    for (;;) {
        reader_settings_t settings;
        reader_status_t status;
        settings_get(&settings);
        app_get_status(&status);
        if (reload) {
            esp_err_t err = apply_config(&settings.display);
            if (err != ESP_OK) {
                ESP_LOGW(TAG, "OLED profile: %s", esp_err_to_name(err));
                lv_obj_invalidate(lv_screen_active());
            }
        }
        portENTER_CRITICAL(&state_mux);
        bool test_pattern = test_pattern_requested;
        int page = navigation.page;
        int setting_focus = navigation.editing ? navigation.row : -1;
        bool confirming = navigation.confirming;
        portEXIT_CRITICAL(&state_mux);
        /* A failed page write stops the panel until it is re-initialised; the
         * I2C bus itself stays valid, so retry every three seconds. */
        if (!panel_ready && panel_on) {
            if (reinit_wait) reinit_wait--;
            else {
                esp_err_t err = panel_start();
                if (err == ESP_OK) {
                    last_contrast = last_invert = last_power = -1;
                    (void)set_invert(settings.display.invert);
                    panel_ready = true;
                    panel_error = ESP_OK;
                    dashboard_reset();
                    ESP_LOGI(TAG, "SH1106 re-initialised");
                } else {
                    panel_error = err;
                    reinit_wait = 30;
                }
            }
        }
        panel_state(&status, settings.display.brightness);
        config.brightness = settings.display.brightness;
        display_get_panel_status(&status);
        dashboard_update(&status, &settings, &config, test_pattern, page,
                         canvas_w, canvas_h, setting_focus, confirming);
        lv_timer_handler();
        uint32_t events = 0;
        xTaskNotifyWait(0, UINT32_MAX, &events, pdMS_TO_TICKS(100));
        reload = (events & RELOAD_BIT) != 0;
    }
}

esp_err_t display_init(void)
{
    if (display_task_handle) return ESP_ERR_INVALID_STATE;
    i2c_master_bus_config_t bus_config = {
        .i2c_port = I2C_NUM_0,
        .sda_io_num = PIN_OLED_SDA,
        .scl_io_num = PIN_OLED_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    panel_error = ESP_ERR_INVALID_STATE;
    esp_err_t err = i2c_new_master_bus(&bus_config, &bus);
    if (err != ESP_OK) return err;
    i2c_device_config_t device = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = OLED_I2C_ADDR,
        .scl_speed_hz = I2C_SPEED_HZ,
    };
    err = i2c_master_bus_add_device(bus, &device, &panel);
    if (err != ESP_OK) { i2c_del_master_bus(bus); bus = NULL; return err; }
    lv_draw_buffer = heap_caps_malloc(FRAME_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    page_buffer = heap_caps_malloc(PAGES * PAGE_BYTES, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!lv_draw_buffer || !page_buffer) { err = ESP_ERR_NO_MEM; goto fail; }
    err = panel_start();
    if (err != ESP_OK) goto fail;
    lv_init();
    lv_tick_set_cb(lv_tick);
    gui_display = lv_display_create(PANEL_W, PANEL_H);
    if (!gui_display) { err = ESP_ERR_NO_MEM; goto fail; }
    lv_display_set_color_format(gui_display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(gui_display, lv_draw_buffer, NULL, FRAME_BYTES,
                           LV_DISPLAY_RENDER_MODE_FULL);
    lv_display_set_flush_cb(gui_display, lv_flush);
    reader_settings_t settings;
    settings_get(&settings);
    err = apply_config(&settings.display);
    if (err != ESP_OK) goto fail;
    portENTER_CRITICAL(&state_mux);
    panel_ready = true;
    panel_error = ESP_OK;
    panel_on = true;
    portEXIT_CRITICAL(&state_mux);
    if (xTaskCreatePinnedToCore(display_task, "oled", 10240, NULL, 2,
                                &display_task_handle, 1) != pdPASS) {
        err = ESP_ERR_NO_MEM;
        goto fail;
    }
    ESP_LOGI(TAG, "SH1106 %dx%d on I2C SDA%d/SCL%d %d Hz, LVGL full refresh",
             PANEL_W, PANEL_H, PIN_OLED_SDA, PIN_OLED_SCL, I2C_SPEED_HZ);
    return ESP_OK;
fail:
    portENTER_CRITICAL(&state_mux);
    panel_ready = false;
    panel_error = err;
    portEXIT_CRITICAL(&state_mux);
    if (gui_display) { lv_display_delete(gui_display); gui_display = NULL; }
    free(lv_draw_buffer); lv_draw_buffer = NULL;
    free(page_buffer); page_buffer = NULL;
    if (panel) { i2c_master_bus_rm_device(panel); panel = NULL; }
    if (bus) { i2c_del_master_bus(bus); bus = NULL; }
    return err;
}

void display_set_test_pattern(bool enabled)
{
    portENTER_CRITICAL(&state_mux);
    test_pattern_requested = enabled;
    portEXIT_CRITICAL(&state_mux);
    display_reload_config();
}

void display_reload_config(void)
{
    if (display_task_handle) xTaskNotify(display_task_handle, RELOAD_BIT, eSetBits);
}

void display_step_page(int direction)
{
    if (direction != -1 && direction != 1) return;
    portENTER_CRITICAL(&state_mux);
    ui_nav_step(&navigation, direction);
    test_pattern_requested = false;
    portEXIT_CRITICAL(&state_mux);
    if (display_task_handle) xTaskNotify(display_task_handle, PAGE_BIT, eSetBits);
}

esp_err_t display_confirm(void)
{
    portENTER_CRITICAL(&state_mux);
    bool was_test = test_pattern_requested;
    if (was_test) test_pattern_requested = false;
    ui_nav_action_t action = ui_nav_confirm(&navigation);
    portEXIT_CRITICAL(&state_mux);
    if (display_task_handle) xTaskNotify(display_task_handle, PAGE_BIT, eSetBits);
    if (was_test) return ESP_OK;
    if (action == UI_NAV_MODE) return app_request_toggle();
    if (action == UI_NAV_REFRESH) return ESP_OK;
    if (action == UI_NAV_SMB) { reader_smb_set_enabled(!reader_smb_enabled()); return ESP_OK; }
    if (action == UI_NAV_RESCAN) return storage_request_rescan();
    if (action == UI_NAV_EJECT) return storage_request_eject();
    if (action == UI_NAV_RESTART) return storage_request_restart();
    if (action == UI_NAV_RESET_WIFI) {
        storage_status_t st; storage_get_status(&st);
        if (st.mode != READER_WIFI || st.ota_active) return ESP_ERR_INVALID_STATE;
        app_reset_network(); return ESP_OK;
    }
    if (action == UI_NAV_TEST) { display_set_test_pattern(true); return ESP_OK; }
    reader_settings_t settings;
    settings_get(&settings);
    if (action == UI_NAV_RESET_DISPLAY) {
        settings.display = (display_config_t){.brightness = 100};
        esp_err_t err = settings_set_display(&settings.display);
        if (err == ESP_OK) display_reload_config();
        return err;
    }
    if (action == UI_NAV_BRIGHTNESS) settings.display.brightness =
        settings.display.brightness >= 100 ? 5 : (settings.display.brightness / 5 + 1) * 5;
    else if (action == UI_NAV_ROTATION) settings.display.rotation = (settings.display.rotation + 90) % 360;
    else if (action == UI_NAV_MIRROR_X) settings.display.mirror_x = !settings.display.mirror_x;
    else if (action == UI_NAV_MIRROR_Y) settings.display.mirror_y = !settings.display.mirror_y;
    else if (action == UI_NAV_INVERT) settings.display.invert = !settings.display.invert;
    esp_err_t err = settings_set_display(&settings.display);
    if (err == ESP_OK) display_reload_config();
    return err;
}
