#include "reader.h"
#include "board.h"
#include "ui_logic.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "buttons";
static TaskHandle_t button_task_handle;
typedef struct {
    int pin;
    ui_button_state_t state;
} button_t;

static void report_action(const char *action, esp_err_t result)
{
    if (result == ESP_OK) return;
    ESP_LOGW(TAG,"%s rejected: %s",action,esp_err_to_name(result));
    app_set_message("BUSY - TRY AFTER TRANSFER");
}

static void button_poll(button_t *b, int64_t now)
{
    int level = gpio_get_level(b->pin);
    reader_status_t status;
    app_get_status(&status);
    ui_button_action_t action = ui_button_step(&b->state,level,now,status.storage.mode == READER_WIFI);
    if (action != UI_BUTTON_NONE) ESP_LOGI(TAG,"GPIO%d action=%d",b->pin,action);
    switch (action) {
    case UI_BUTTON_TOGGLE:
        report_action("Center confirm",display_confirm()); break;
    case UI_BUTTON_PREV:
        display_step_page(-1); break;
    case UI_BUTTON_NEXT:
        display_step_page(1); break;
    case UI_BUTTON_RESET_NETWORK:
        app_reset_network(); break;
    case UI_BUTTON_ADAPTER:
        /* App/storage arbitrate power policy, active writes and host ownership. */
        report_action("Adapter WiFi",app_request_mode(true,true)); break;
    case UI_BUTTON_CANCELLED:
        app_set_message("MODE HOLD CANCELLED"); break;
    default: break;
    }
}

static void button_task(void *arg)
{
    (void)arg;
    button_t left = {.pin=PIN_BUTTON_LEFT,.state={.raw=1,.stable=1,.debounce_ms=30,
                                               .short_action=UI_BUTTON_PREV}};
    button_t center = {.pin=PIN_BUTTON_CENTER,.state={.raw=1,.stable=1,
                                                     .debounce_ms=30,.is_mode=true}};
    button_t right = {.pin=PIN_BUTTON_RIGHT,.state={.raw=1,.stable=1,.debounce_ms=80,
                                                  .short_action=UI_BUTTON_NEXT}};
    /* GPIO5 has 1 uF to ground and only our internal pull-up. Allow RC settling. */
    vTaskDelay(pdMS_TO_TICKS(300));
    for (;;) {
        int64_t now=esp_timer_get_time();
        button_poll(&left,now);
        button_poll(&center,now);
        button_poll(&right,now);
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

esp_err_t buttons_init(void)
{
    if (button_task_handle) return ESP_ERR_INVALID_STATE;
    gpio_config_t input = {.pin_bit_mask=(1ULL<<PIN_BUTTON_LEFT)|
                          (1ULL<<PIN_BUTTON_CENTER)|(1ULL<<PIN_BUTTON_RIGHT),
        .mode=GPIO_MODE_INPUT,.pull_up_en=GPIO_PULLUP_ENABLE,
        .pull_down_en=GPIO_PULLDOWN_DISABLE,.intr_type=GPIO_INTR_DISABLE};
    esp_err_t err=gpio_config(&input);
    if (err != ESP_OK) return err;
    if (xTaskCreate(button_task,"buttons",3072,NULL,3,&button_task_handle) != pdPASS)
        return ESP_ERR_NO_MEM;
    /* GPIO0 remains a ROM strap at power-on; app reads it only after boot. */
    return ESP_OK;
}
