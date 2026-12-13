#pragma once
#include <stdbool.h>
#include <stdint.h>

/* Hardware-independent UI geometry and debounce state machines.
 * The panel RAM is always 128x64; 90/270 lay the canvas out as 64x128 and the
 * flush callback rotates it into the panel. */
#define UI_PANEL_WIDTH 128
#define UI_PANEL_HEIGHT 64

static inline bool ui_canvas_swapped(int rotation) {
    return rotation == 90 || rotation == 270;
}

static inline bool ui_native_coordinate(int rotation, bool mirror_x, bool mirror_y,
                                       int x, int y, int *nx, int *ny)
{
    if (rotation != 0 && rotation != 90 && rotation != 180 && rotation != 270)
        return false;
    int width = ui_canvas_swapped(rotation) ? UI_PANEL_HEIGHT : UI_PANEL_WIDTH;
    int height = ui_canvas_swapped(rotation) ? UI_PANEL_WIDTH : UI_PANEL_HEIGHT;
    if (x < 0 || y < 0 || x >= width || y >= height) return false;
    if (mirror_x) x = width - 1 - x;
    if (mirror_y) y = height - 1 - y;
    switch (rotation) {
    case 90: *nx=y; *ny=UI_PANEL_HEIGHT-1-x; break;
    case 180: *nx=UI_PANEL_WIDTH-1-x; *ny=UI_PANEL_HEIGHT-1-y; break;
    case 270: *nx=UI_PANEL_WIDTH-1-y; *ny=x; break;
    default: *nx=x; *ny=y; break;
    }
    return true;
}

typedef enum {
    UI_BUTTON_NONE, UI_BUTTON_TOGGLE, UI_BUTTON_ADAPTER,
    UI_BUTTON_RESET_NETWORK, UI_BUTTON_PREV, UI_BUTTON_NEXT, UI_BUTTON_CANCELLED
} ui_button_action_t;

typedef struct {
    int raw, stable;
    int64_t changed_at, pressed_at;
    unsigned debounce_ms;
    bool is_mode, armed, consumed, wifi_at_press;
    ui_button_action_t short_action;
} ui_button_state_t;

static inline ui_button_action_t ui_button_step(ui_button_state_t *b, int level,
                                               int64_t now, bool currently_wifi)
{
    if (level != b->raw) { b->raw=level; b->changed_at=now; }
    if (now-b->changed_at < (int64_t)b->debounce_ms*1000) return UI_BUTTON_NONE;
    if (!b->armed) { if (level) b->armed=true; else return UI_BUTTON_NONE; }
    if (level != b->stable) {
        b->stable=level;
        if (!level) {
            b->pressed_at=now;
            b->consumed=false;
            b->wifi_at_press=currently_wifi;
        } else if (!b->consumed) {
            b->consumed=true;
            if (!b->is_mode) return b->short_action;
            if (now-b->pressed_at < 1000000) return UI_BUTTON_TOGGLE;
            return UI_BUTTON_CANCELLED;
        }
    }
    if (level || b->consumed || !b->is_mode) return UI_BUTTON_NONE;
    int64_t held=now-b->pressed_at;
    if (b->wifi_at_press && held >= 8000000) {
        b->consumed=true;
        return UI_BUTTON_RESET_NETWORK;
    }
    if (!b->wifi_at_press && held >= 3000000) {
        b->consumed=true;
        return UI_BUTTON_ADAPTER;
    }
    return UI_BUTTON_NONE;
}
