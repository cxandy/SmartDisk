#pragma once
#include <stdbool.h>
#include <stdint.h>

/* The OLED has no backlight: brightness drives panel contrast (0x81). */
static inline int contrast_percent(int requested) {
  if (requested < 0)
    return 0;
  if (requested > 100)
    return 100;
  return requested;
}

/* 0..100 % to the SH1106 contrast byte; the panel is linear over 0..255. */
static inline uint32_t contrast_value(int percent) {
  int level = contrast_percent(percent);
  return (uint32_t)(level * 255 + 50) / 100u;
}
