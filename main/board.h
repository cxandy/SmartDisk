#pragma once
/* 2026-12-12 user-confirmed wiring revision over the archived netlists.
 * TF card moved to its own pin set. The display was replaced on 2026-12-13 by a
 * 1.3" 128x64 I2C OLED (SH1106): SCL on IO11, SDA on IO21. See
 * hardware/pin-revision-2026-12-12.json and -2026-12-13.json. GPIO46 must stay
 * low or unconnected; IO3 keeps R13's 10k pull-up and is only a JTAG strap.
 * IO43 is SD_CLK, so the UART0 console stays off. */
#define PIN_USB_DM 19
#define PIN_USB_DP 20
#define PIN_SD_CLK 43
#define PIN_SD_CMD 38
#define PIN_SD_D0 12
#define PIN_SD_D1 13
#define PIN_SD_D2 14
#define PIN_SD_D3 47
/* 1.3" 128x64 monochrome OLED, SH1106 controller, 7-bit address 0x3C.
 * The module carries its own SCL/SDA pull-ups; the old backlight transistor
 * network on IO11 must be removed before IO11 is used as SCL. */
#define PIN_OLED_SCL 11
#define PIN_OLED_SDA 21
#define OLED_I2C_ADDR 0x3C
/* Reading the screen with USB-A pointing down: left / centre / right. */
#define PIN_BUTTON_LEFT 18 /* SW3 / MODE_KEY; not a boot strapping pin */
#define PIN_BUTTON_CENTER 0 /* SW2, ROM BOOT strap at power-on */
#define PIN_BUTTON_RIGHT 5 /* SW1, 1 uF RC; never a hardware reset */
