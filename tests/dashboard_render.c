#include "dashboard.h"
#include "lvgl.h"
#include "ui_logic.h"
#include "ui_navigation.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#ifdef _WIN32
#include <stdlib.h>
#include <windows.h>

/* DbgHelp requires the Windows types declared above. */
#include <dbghelp.h>
#pragma comment(lib, "dbghelp.lib")
static LONG WINAPI trace_exception(EXCEPTION_POINTERS *e) {
  HANDLE process = GetCurrentProcess();
  SymInitialize(process, NULL, TRUE);
  CONTEXT context = *e->ContextRecord;
  STACKFRAME64 frame = {0};
  frame.AddrPC.Offset = context.Rip;
  frame.AddrFrame.Offset = context.Rbp;
  frame.AddrStack.Offset = context.Rsp;
  frame.AddrPC.Mode = frame.AddrFrame.Mode = frame.AddrStack.Mode =
      AddrModeFlat;
  fprintf(stderr, "Native renderer exception: %lx\n",
          e->ExceptionRecord->ExceptionCode);
  for (int i = 0; i < 30; i++) {
    char buffer[sizeof(SYMBOL_INFO) + MAX_SYM_NAME] = {0};
    SYMBOL_INFO *symbol = (SYMBOL_INFO *)buffer;
    symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
    symbol->MaxNameLen = MAX_SYM_NAME;
    DWORD64 offset = 0;
    if (SymFromAddr(process, frame.AddrPC.Offset, &offset, symbol))
      fprintf(stderr, "  %s + %llu\n", symbol->Name,
              (unsigned long long)offset);
    if (!StackWalk64(IMAGE_FILE_MACHINE_AMD64, process, GetCurrentThread(),
                     &frame, &context, NULL, SymFunctionTableAccess64,
                     SymGetModuleBase64, NULL))
      break;
  }
  return EXCEPTION_EXECUTE_HANDLER;
}
#endif
void settings_get_smb(reader_smb_config_t *out) {
  memset(out, 0, sizeof(*out));strcpy(out->share_name,"TFTEST");strcpy(out->directory,"/smb-test");
}
static int screen_w = UI_PANEL_WIDTH, screen_h = UI_PANEL_HEIGHT;
static unsigned char frame[UI_PANEL_WIDTH * UI_PANEL_HEIGHT * 2];
static unsigned char draw[UI_PANEL_WIDTH * UI_PANEL_HEIGHT * 2];
static void flush(lv_display_t *d, const lv_area_t *a, uint8_t *p) {
  assert(a->x1 == 0 && a->y1 == 0 && a->x2 == screen_w - 1 &&
         a->y2 == screen_h - 1);
  memcpy(frame, p, (size_t)screen_w * screen_h * 2);
  lv_display_flush_ready(d);
}
static void validate_children(lv_obj_t *root) {
  for (unsigned i = 0; i < lv_obj_get_child_count(root); i++) {
    lv_obj_t *o = lv_obj_get_child(root, i);
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    if (!(a.x1 >= 0 && a.y1 >= 0 && a.x2 < screen_w && a.y2 < screen_h)) {
      fprintf(stderr, "BOUNDS %d,%d %d,%d screen %d,%d\n", (int)a.x1, (int)a.y1,
              (int)a.x2, (int)a.y2, screen_w, screen_h);
      assert(0);
    }
    lv_area_t parent_area;
    lv_obj_get_coords(root, &parent_area);
    assert(a.x1 >= parent_area.x1 && a.y1 >= parent_area.y1 &&
           a.x2 <= parent_area.x2 && a.y2 <= parent_area.y2);
    validate_children(o);
    if (!lv_obj_check_type(o, &lv_label_class))
      continue;
    const char *t = lv_label_get_text(o);
    const lv_font_t *font = lv_obj_get_style_text_font(o, 0);
    const unsigned char *p = (const unsigned char *)t;
    while (*p) {
      uint32_t cp = *p++;
      if (cp >= 0xe0) {
        cp = (cp & 15) << 12;
        cp |= (*p++ & 63) << 6;
        cp |= *p++ & 63;
      } else if (cp >= 0xc0) {
        cp = (cp & 31) << 6;
        cp |= *p++ & 63;
      }
      lv_font_glyph_dsc_t gd;
      assert(lv_font_get_glyph_dsc(font, &gd, cp, 0));
    }
    lv_label_long_mode_t mode = lv_label_get_long_mode(o);
    if (mode == LV_LABEL_LONG_SCROLL_CIRCULAR || mode == LV_LABEL_LONG_DOT)
      continue;
    lv_point_t size;
    lv_text_get_size(&size, t, font, 0, 0, 1000, LV_TEXT_FLAG_NONE);
    if (size.x > lv_obj_get_width(o)) {
      fprintf(stderr, "CLIPPED: %s width %d > %d\n", t, size.x,
              (int)lv_obj_get_width(o));
      assert(0);
    }
    assert(size.y <= lv_obj_get_height(o));
  }
}
static void validate(void) { validate_children(lv_screen_active()); }
static void snapshot(const char *name) {
  char path[256];
  snprintf(path, sizeof(path), "%s.ppm", name);
  FILE *f = fopen(path, "wb");
  assert(f);
  fprintf(f, "P6\n%d %d\n255\n", screen_w, screen_h);
  for (int i = 0; i < screen_w * screen_h; i++) {
    unsigned v = frame[i * 2] | frame[i * 2 + 1] << 8;
    unsigned char rgb[] = {((v >> 11) & 31) * 255 / 31,
                           ((v >> 5) & 63) * 255 / 63, (v & 31) * 255 / 31};
    fwrite(rgb, 1, 3, f);
  }
  fclose(f);
}
int main(void) {
#ifdef _WIN32
  SetUnhandledExceptionFilter(trace_exception);
  _set_error_mode(_OUT_TO_STDERR);
  _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
#endif
  lv_init();
  lv_display_t *d = lv_display_create(UI_PANEL_WIDTH, UI_PANEL_HEIGHT);
  lv_display_set_color_format(d, LV_COLOR_FORMAT_RGB565);
  lv_display_set_buffers(d, draw, NULL, sizeof(draw),
                         LV_DISPLAY_RENDER_MODE_FULL);
  lv_display_set_flush_cb(d, flush);
  reader_status_t s = {0};
  reader_settings_t cfg = {0};
  cfg.display.brightness = 100;
  strcpy(cfg.device_password, "aB3dE5gH7jK9mN2p");
  s.storage.card_present = true;
  s.storage.capacity_bytes = 32ULL * 1024 * 1024 * 1024;
  s.usb_read_bps = 524288;
  s.usb_write_bps = 262144;
  s.storage.mode = READER_WIFI;
  s.storage.fs_mounted = true;
  s.storage.free_bytes = 8ULL * 1024 * 1024 * 1024;
  strcpy(s.storage.filesystem, "exFAT");
  s.network.ap_active = true;
  s.network.ap_clients = 2;
  strcpy(s.network.ap_ssid, "TFReader-ABCDEF");
  strcpy(s.network.ap_ip, "192.168.4.1");
  s.smb_enabled = s.smb_ready = true;
  s.display_level = 100;
  s.display_contrast = 255;
  s.display_ready = true;
  s.display_on = true;
  s.uptime_seconds = 3 * 3600 + 120;
  s.wifi_tx_bps = 1048576;
  s.wifi_rx_bps = 2097152;
  /* Landscape 128x64 and portrait 64x128, every page and every focus. */
  for (int orientation = 0; orientation < 2; orientation++) {
    screen_w = orientation ? UI_PANEL_HEIGHT : UI_PANEL_WIDTH;
    screen_h = orientation ? UI_PANEL_WIDTH : UI_PANEL_HEIGHT;
    lv_display_set_resolution(d, screen_w, screen_h);
    for (int page = 0; page < UI_PAGE_COUNT; page++) {
      int count = ui_nav_rows(page);
      for (int focus = -1; focus < count; focus++) {
        dashboard_update(&s, &cfg, &cfg.display, false, page, screen_w,
                         screen_h, focus, false);
        lv_refr_now(d);
        validate();
        char name[64];
        snprintf(name, sizeof(name), "oled-%d-%d-%d", orientation, page,
                 focus);
        snapshot(name);
      }
    }
    const int confirm_pages[] = {UI_PAGE_SMB, UI_PAGE_STORAGE, UI_PAGE_SYSTEM,
                                 UI_PAGE_DISPLAY};
    for (int i = 0; i < 4; i++)
      for (int focus = 0; focus < 2; focus++) {
        dashboard_update(&s, &cfg, &cfg.display, false, confirm_pages[i],
                         screen_w, screen_h, focus, true);
        lv_refr_now(d);
        validate();
        char name[64];
        snprintf(name, sizeof(name), "confirm-%d-%d-%d", orientation,
                 confirm_pages[i], focus);
        snapshot(name);
      }
    /* Dynamic updates exercise empty/full storage, zero/peak rates, disabled
       services, and display switches without rebuilding. */
    for (int state = 0; state < 3; state++) {
      reader_status_t edge = s;
      edge.storage.card_present = state != 0;
      edge.storage.free_bytes = state == 1 ? edge.storage.capacity_bytes : 0;
      edge.usb_read_bps = edge.usb_write_bps = state == 1 ? 0 : UINT32_MAX;
      edge.wifi_rx_bps = edge.wifi_tx_bps = state == 1 ? 0 : UINT32_MAX;
      edge.smb_enabled = state != 0;
      edge.smb_ready = state == 2;
      edge.display_ready = state != 0;
      edge.display_on = state != 0;
      edge.display_level = state == 2 ? 100 : 5;
      edge.display_contrast = state == 2 ? 255 : 13;
      edge.network.ap_active = state != 0;
      cfg.display.brightness = state == 2 ? 100 : 5;
      cfg.display.mirror_x = cfg.display.mirror_y = cfg.display.invert =
          state != 0;
      for (int page = 0; page < UI_PAGE_COUNT; page++)
        for (int focus = -1; focus < ui_nav_rows(page); focus++) {
          dashboard_update(&edge, &cfg, &cfg.display, false, page, screen_w,
                           screen_h, focus, false);
          lv_refr_now(d);
          validate();
        }
    }
    dashboard_update(&s, &cfg, &cfg.display, true, 0, screen_w, screen_h, -1,
                     false);
    lv_refr_now(d);
    validate();
    s.storage.awaiting_eject = true;
    dashboard_update(&s, &cfg, &cfg.display, false, 0, screen_w, screen_h, -1,
                     false);
    lv_refr_now(d);
    validate();
    s.storage.awaiting_eject = false;
  }
  /* Exercise timer updates and page destruction after timer updates. */
  for (int page = 0; page < UI_PAGE_COUNT; page++) {
    dashboard_update(&s, &cfg, &cfg.display, false, page, screen_w, screen_h,
                     -1, false);
    for (int tick = 0; tick < 40; tick++) {
      lv_tick_inc(100);
      lv_timer_handler();
      lv_refr_now(d);
      validate();
    }
  }
  puts("PASS real LVGL: 8 pages, landscape 128x64 and portrait 64x128, all "
       "selections/confirmations, dynamic states, nested bounds and glyphs");
  return 0;
}
