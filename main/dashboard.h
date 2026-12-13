#pragma once
#include "reader.h"

/* LVGL objects are owned exclusively by the display task. */
void dashboard_reset(void);
void dashboard_update(const reader_status_t *status, const reader_settings_t *settings,
                      const display_config_t *config, bool calibration, int page,
                      int width, int height, int setting_focus, bool confirming);
