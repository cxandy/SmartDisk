#ifndef LV_CONF_H
#define LV_CONF_H

/* Small RGB565 status dashboard. LVGL objects use the C heap; the application
 * allocates its framebuffers explicitly in PSRAM and its SPI staging in DMA RAM. */
#define LV_COLOR_FORMAT_DEFAULT LV_COLOR_FORMAT_RGB565
#define LV_USE_STDLIB_MALLOC LV_STDLIB_CLIB
#define LV_USE_STDLIB_STRING LV_STDLIB_CLIB
#define LV_USE_STDLIB_SPRINTF LV_STDLIB_CLIB
#define LV_USE_OS LV_OS_NONE
#define LV_USE_LOG 0
#define LV_FONT_MONTSERRAT_8 1
#define LV_FONT_MONTSERRAT_10 1
#define LV_FONT_MONTSERRAT_12 1
#define LV_FONT_MONTSERRAT_14 1
#define LV_FONT_DEFAULT &lv_font_montserrat_10
#define LV_USE_ARC 1
#define LV_USE_BAR 1
#define LV_USE_LABEL 1

#endif
