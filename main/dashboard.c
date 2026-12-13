#include "dashboard.h"
#include "lvgl.h"
#include "ui_navigation.h"
#include "qrcodegen.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>

LV_FONT_DECLARE(reader_font_10);

/* 128x64 monochrome OLED. Two colours only; the selected row is drawn as
 * inverse video. Every page is a short list of "name ... value" rows, laid out
 * as one line per row in landscape and two lines per row in portrait. */
#define INK 0xffffffu
#define BG 0x000000u
#define ROWS 3

static int last_page = -1, last_width, last_height, last_group, last_focus;
static bool last_confirming, last_test;
static lv_obj_t *title, *counter, *footer, *confirm_text, *confirm_hint, *divider;
static lv_obj_t *row_box[ROWS], *row_name[ROWS], *row_value[ROWS];
static lv_obj_t *qr_img, *qr_label;
static lv_image_dsc_t qr_dsc;
static uint16_t qr_pixels[64 * 64];
static char last_qr_url[64];
static bool portrait;

static lv_obj_t *box(lv_obj_t *parent, int x, int y, int w, int h,
                     uint32_t color) {
  lv_obj_t *o = lv_obj_create(parent);
  lv_obj_remove_style_all(o);
  lv_obj_set_pos(o, x, y);
  lv_obj_set_size(o, w, h);
  lv_obj_set_style_bg_color(o, lv_color_hex(color), 0);
  lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
  lv_obj_set_scrollable(o, false);
  return o;
}
static lv_obj_t *label(lv_obj_t *parent, int x, int y, int w, uint32_t color) {
  lv_obj_t *o = lv_label_create(parent);
  lv_obj_remove_style_all(o);
  lv_obj_set_pos(o, x, y);
  lv_obj_set_size(o, w, 12);
  lv_obj_set_style_text_font(o, &reader_font_10, 0);
  lv_obj_set_style_text_color(o, lv_color_hex(color), 0);
  lv_label_set_long_mode(o, LV_LABEL_LONG_DOT);
  lv_label_set_text(o, "");
  return o;
}
static void right(lv_obj_t *o) {
  lv_obj_set_style_text_align(o, LV_TEXT_ALIGN_RIGHT, 0);
}
static void center(lv_obj_t *o) {
  lv_obj_set_style_text_align(o, LV_TEXT_ALIGN_CENTER, 0);
}
static void set(lv_obj_t *o, const char *s) {
  if (strcmp(lv_label_get_text(o), s)) lv_label_set_text(o, s);
}

void dashboard_reset(void) { last_page = -1; }

static int row_pitch(int h) {
  int pitch = (h - 26) / ROWS;
  if (pitch < 12) pitch = 12;
  if (pitch > 34) pitch = 34;
  return pitch;
}
static int row_y(int i, int h) { return 14 + i * row_pitch(h); }

static bool qr_make(const char *url, int max_pixels)
{
  if (!url || !url[0] || max_pixels < 21) return false;
  uint8_t qr[qrcodegen_BUFFER_LEN_FOR_VERSION(4)];
  uint8_t tmp[qrcodegen_BUFFER_LEN_FOR_VERSION(4)];
  if (!qrcodegen_encodeText(url, tmp, qr, qrcodegen_Ecc_LOW, 2, 4,
                            qrcodegen_Mask_AUTO, true))
    return false;
  int size = qrcodegen_getSize(qr);
  int quiet = 2;
  int scale = max_pixels / (size + quiet * 2);
  if (scale < 1) {
    quiet = 1;
    scale = max_pixels / (size + quiet * 2);
  }
  if (scale < 1) return false;
  int total = (size + quiet * 2) * scale;
  /* Standard polarity: the quiet zone and light modules are lit pixels. */
  for (int i = 0; i < total * total; ++i) qr_pixels[i] = 0xFFFF;
  for (int y = 0; y < size; ++y)
    for (int x = 0; x < size; ++x)
      if (qrcodegen_getModule(qr, x, y))
        for (int dy = 0; dy < scale; ++dy)
          for (int dx = 0; dx < scale; ++dx)
            qr_pixels[((quiet + y) * scale + dy) * total +
                      (quiet + x) * scale + dx] = 0x0000;
  qr_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
  qr_dsc.header.cf = LV_COLOR_FORMAT_RGB565;
  qr_dsc.header.w = total;
  qr_dsc.header.h = total;
  qr_dsc.header.stride = total * 2;
  qr_dsc.data_size = (uint32_t)(total * total * 2);
  qr_dsc.data = (const uint8_t *)qr_pixels;
  return true;
}

static void build(bool test, int w, int h, bool confirming) {
  portrait = w < h;
  int row_h = portrait ? 24 : 12;
  /* Landscape keeps a narrow name column so an IPv4 address still fits on
   * the value side; portrait stacks the value under the name. */
  int name_w = portrait ? w - 6 : 42;
  int value_x = portrait ? 3 : 44;
  int value_w = portrait ? w - 6 : w - 47;
  int value_dy = portrait ? 13 : 0;
  lv_obj_t *root = lv_screen_active();
  lv_obj_clean(root);
  lv_obj_remove_style_all(root);
  lv_obj_set_style_bg_color(root, lv_color_hex(BG), 0);
  lv_obj_set_style_bg_opa(root, LV_OPA_COVER, 0);
  lv_obj_set_scrollable(root, false);

  if (test) {
    /* Panel check: frame, corner blocks and a centre cross. */
    box(root, 0, 0, w, 1, INK);
    box(root, 0, h - 1, w, 1, INK);
    box(root, 0, 0, 1, h, INK);
    box(root, w - 1, 0, 1, h, INK);
    int s = 7;
    box(root, 0, 0, s, s, INK);
    box(root, w - s, 0, s, s, INK);
    box(root, 0, h - s, s, s, INK);
    box(root, w - s, h - s, s, s, INK);
    box(root, 0, h / 2, w, 1, INK);
    box(root, w / 2, 0, 1, h, INK);
    lv_obj_t *name = label(root, 2, h / 2 - 13, w - 4, INK);
    lv_label_set_text(name, "SH1106 128x64");
    center(name);
    lv_obj_t *hint = label(root, 2, h / 2 + 1, w - 4, INK);
    lv_label_set_text(hint, portrait ? "左右返回" : "左右取消");
    center(hint);
    footer = label(root, 3, h - 12, w - 6, INK);
    set(footer, "I2C 0x3C");
    center(footer);
    return;
  }

  title = label(root, 3, 0, w - 42, INK);
  counter = label(root, w - 38, 0, 35, INK);
  right(counter);
  divider = box(root, 0, 12, w, 1, INK);
  for (int i = 0; i < ROWS; i++) {
    int y = row_y(i, h);
    row_box[i] = box(root, 1, y, w - 2, row_h, INK);
    lv_obj_set_style_bg_opa(row_box[i], LV_OPA_TRANSP, 0);
    row_name[i] = label(root, 3, y, name_w, INK);
    row_value[i] = label(root, value_x, y + value_dy, value_w, INK);
    if (!portrait) right(row_value[i]);
  }
  footer = label(root, 3, h - 12, w - 6, INK);
  center(footer);

  qr_img = lv_image_create(root);
  lv_obj_remove_style_all(qr_img);
  lv_obj_add_flag(qr_img, LV_OBJ_FLAG_HIDDEN);
  qr_label = label(root, 0, 0, w - 6, INK);
  lv_obj_add_flag(qr_label, LV_OBJ_FLAG_HIDDEN);
  last_qr_url[0] = 0;

  if (confirming) {
    box(root, 0, 13, w, h - 26, INK);
    confirm_text = label(root, 2, h / 2 - 14, w - 4, BG);
    center(confirm_text);
    confirm_hint = label(root, 2, h / 2 + 2, w - 4, BG);
    center(confirm_hint);
  }
}

static const char *page_name(int page) {
  static const char *const names[] = {"仪表", "网络", "模式", "显示",
                                      "SMB",  "存储", "系统", "关于"};
  return page >= 0 && page < UI_PAGE_COUNT ? names[page] : "仪表";
}

static void amount(char *out, size_t n, uint64_t bytes) {
  if (bytes >= 100ULL * 1024 * 1024 * 1024)
    snprintf(out, n, "%.0fG", (double)bytes / (1024ULL * 1024 * 1024));
  else if (bytes >= 1024ULL * 1024 * 1024)
    snprintf(out, n, "%.1fG", (double)bytes / (1024ULL * 1024 * 1024));
  else
    snprintf(out, n, "%lluM", (unsigned long long)(bytes / (1024 * 1024)));
}
static void speed(char *out, size_t n, uint32_t bps) {
  if (bps >= 100U * 1024 * 1024)
    snprintf(out, n, "%.0fM/s", (double)bps / (1024 * 1024));
  else if (bps >= 1024 * 1024)
    snprintf(out, n, "%.1fM/s", (double)bps / (1024 * 1024));
  else if (bps >= 1024)
    snprintf(out, n, "%.0fK/s", (double)bps / 1024);
  else
    snprintf(out, n, "%luB/s", (unsigned long)bps);
}

/* Fills name/value for one visible row of a page. */
static bool row_content(int page, int row, const reader_status_t *s,
                        const reader_settings_t *settings,
                        const display_config_t *c, char *name, size_t nn,
                        char *value, size_t vn) {
  name[0] = value[0] = 0;
  if (page == UI_PAGE_HOME) {
    bool known = s->storage.fs_mounted && s->storage.capacity_bytes &&
                 s->storage.free_bytes <= s->storage.capacity_bytes;
    bool usb = s->storage.mode != READER_WIFI;
    if (row == 0) {
      snprintf(name, nn, "容量");
      if (s->storage.card_present) amount(value, vn, s->storage.capacity_bytes);
      else snprintf(value, vn, "无卡");
    } else if (row == 1) {
      snprintf(name, nn, "已用");
      if (known)
        snprintf(value, vn, "%d%%", (int)((s->storage.capacity_bytes -
                                           s->storage.free_bytes) * 100 /
                                          s->storage.capacity_bytes));
      else snprintf(value, vn, "--");
    } else {
      snprintf(name, nn, usb ? "读取" : "下载");
      speed(value, vn, usb ? s->usb_read_bps : s->wifi_tx_bps);
    }
    return true;
  }
  if (page == UI_PAGE_NETWORK) {
    if (row == 0) {
      snprintf(name, nn, "名称");
      snprintf(value, vn, "%s", s->network.sta_connected ? s->network.ssid
                               : s->network.ap_active ? s->network.ap_ssid
                                                      : "未连接");
    } else if (row == 1) {
      snprintf(name, nn, "地址");
      snprintf(value, vn, "%s", s->network.sta_connected ? s->network.ip
                               : s->network.ap_active ? s->network.ap_ip
                                                      : "--");
    } else {
      snprintf(name, nn, "密码");
      snprintf(value, vn, "%s", settings->device_password);
    }
    return true;
  }
  if (page == UI_PAGE_MODE) {
    bool usb = s->storage.mode == READER_USB ||
               s->storage.mode == READER_WAIT_EJECT;
    bool wifi = s->storage.mode == READER_WIFI;
    if (row == 0) {
      snprintf(name, nn, "USB");
      snprintf(value, vn, usb ? "使用中" : "待命");
    } else if (row == 1) {
      snprintf(name, nn, "无线");
      snprintf(value, vn, wifi ? "使用中" : "待命");
    } else {
      snprintf(name, nn, "适配器");
      snprintf(value, vn, s->adapter_mode ? "开" : "关");
    }
    return true;
  }
  if (page == UI_PAGE_DISPLAY) {
    switch (row) {
    case 0: snprintf(name, nn, "旋转"); snprintf(value, vn, "%d°", c->rotation); break;
    case 1: snprintf(name, nn, "亮度"); snprintf(value, vn, "%d%%", c->brightness); break;
    case 2: snprintf(name, nn, "镜像X"); snprintf(value, vn, c->mirror_x ? "开" : "关"); break;
    case 3: snprintf(name, nn, "镜像Y"); snprintf(value, vn, c->mirror_y ? "开" : "关"); break;
    case 4: snprintf(name, nn, "反色"); snprintf(value, vn, c->invert ? "开" : "关"); break;
    case 5: snprintf(name, nn, "测试图"); snprintf(value, vn, "执行"); break;
    case 6: snprintf(name, nn, "面板"); snprintf(value, vn, "128x64"); break;
    case 7: snprintf(name, nn, "恢复默认"); snprintf(value, vn, "需确认"); break;
    case 8: snprintf(name, nn, "返回"); snprintf(value, vn, "翻页"); break;
    default: return false;
    }
    return true;
  }
  if (page == UI_PAGE_SMB) {
    if (row == 0) {
      snprintf(name, nn, "状态");
      snprintf(value, vn, "%s", s->smb_ready ? "运行中"
                               : s->smb_enabled ? "待挂载"
                                                : "已暂停");
    } else if (row == 1) {
      reader_smb_config_t sharing;
      settings_get_smb(&sharing);
      snprintf(name, nn, "共享");
      snprintf(value, vn, "%s", sharing.share_name);
    } else {
      snprintf(name, nn, "开关");
      snprintf(value, vn, "%s", s->smb_enabled ? "启用" : "暂停");
    }
    return true;
  }
  if (page == UI_PAGE_STORAGE) {
    if (row == 0) {
      snprintf(name, nn, "扫描");
      snprintf(value, vn, "%s",
               s->storage.card_present ? s->storage.filesystem : "无卡");
    } else if (row == 1) {
      snprintf(name, nn, "移除"); snprintf(value, vn, "需确认");
    } else {
      snprintf(name, nn, "返回"); snprintf(value, vn, "翻页");
    }
    return true;
  }
  if (page == UI_PAGE_SYSTEM) {
    if (row == 0) {
      snprintf(name, nn, "重置网络"); snprintf(value, vn, "需确认");
    } else if (row == 1) {
      snprintf(name, nn, "重启"); snprintf(value, vn, "需确认");
    } else {
      snprintf(name, nn, "返回"); snprintf(value, vn, "翻页");
    }
    return true;
  }
  if (row == 0) {
    snprintf(name, nn, "版本"); snprintf(value, vn, "v%s", READER_VERSION);
  } else if (row == 1) {
    snprintf(name, nn, "面板"); snprintf(value, vn, "128x64");
  } else {
    unsigned long hours = (unsigned long)(s->uptime_seconds / 3600);
    snprintf(name, nn, "运行");
    if (hours) snprintf(value, vn, "%luh", hours);
    else snprintf(value, vn, "%lum", (unsigned long)(s->uptime_seconds / 60));
  }
  return true;
}

/* A full IPv4 address is wider than the column beside the QR code. Split at
 * the dot that balances the two lines, using the 6 px digit / 3 px dot
 * metrics of the UI font. Single-line addresses stay unsplit. */
static bool split_ip(const char *ip, int width, char *first, size_t first_size,
                     char *second, size_t second_size)
{
  first[0] = second[0] = 0;
  if (!ip) return false;
  int total = 0;
  for (const char *p = ip; *p; ++p) total += *p == '.' ? 3 : 6;
  if (total <= width) {
    strlcpy(first, ip, first_size);
    return false;
  }
  int best = -1, best_width = 1 << 20;
  for (int i = 1; ip[i]; ++i) {
    if (ip[i] != '.') continue;
    int left = 0;
    for (int j = 0; j <= i; ++j) left += ip[j] == '.' ? 3 : 6;
    int right = total - left;
    int widest = left > right ? left : right;
    if (widest < best_width) {
      best_width = widest;
      best = i + 1;
    }
  }
  if (best < 0 || best_width > width) return false;
  memcpy(first, ip, (size_t)best);
  first[best] = 0;
  strlcpy(second, ip + best, second_size);
  return true;
}

void dashboard_update(const reader_status_t *s,
                      const reader_settings_t *settings,
                      const display_config_t *c, bool test, int page,
                      int width, int height, int focus, bool confirming) {
  if (page < 0 || page >= UI_PAGE_COUNT) page = UI_PAGE_HOME;
  int group = page == UI_PAGE_DISPLAY && focus >= 0 ? focus / ROWS : 0;
  portrait = width < height;
  if (page != last_page || width != last_width || height != last_height ||
      group != last_group || focus != last_focus ||
      confirming != last_confirming || test != last_test) {
    build(test, width, height, confirming);
    last_page = page;
    last_width = width;
    last_height = height;
    last_group = group;
    last_focus = focus;
    last_confirming = confirming;
    last_test = test;
  }
  if (test) return;

  set(title, page_name(page));
  char b[16];
  if (page == UI_PAGE_DISPLAY)
    snprintf(b, sizeof(b), "%d/3", group + 1);
  else
    snprintf(b, sizeof(b), "%d/%d", page + 1, UI_PAGE_COUNT);
  set(counter, b);

  for (int i = 0; i < ROWS; i++) {
    int row = page == UI_PAGE_DISPLAY ? group * ROWS + i : i;
    char name[32], value[40];
    bool filled = false;
    if (page == UI_PAGE_DISPLAY ? row < ui_nav_rows(page) : true)
      filled = row_content(page, row, s, settings, c, name, sizeof(name),
                           value, sizeof(value));
    if (!filled) {
      lv_obj_add_flag(row_name[i], LV_OBJ_FLAG_HIDDEN);
      lv_obj_add_flag(row_value[i], LV_OBJ_FLAG_HIDDEN);
      lv_obj_add_flag(row_box[i], LV_OBJ_FLAG_HIDDEN);
      continue;
    }
    lv_obj_remove_flag(row_name[i], LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(row_value[i], LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(row_box[i], LV_OBJ_FLAG_HIDDEN);
    bool selected = focus == row && !confirming;
    lv_obj_set_style_bg_opa(row_box[i], selected ? LV_OPA_COVER : LV_OPA_TRANSP,
                            0);
    uint32_t ink = selected ? BG : INK;
    lv_obj_set_style_text_color(row_name[i], lv_color_hex(ink), 0);
    lv_obj_set_style_text_color(row_value[i], lv_color_hex(ink), 0);
    set(row_name[i], name);
    set(row_value[i], value);
  }

  /* On the STA network page replace the text rows with a QR code for the
   * device URL: scan it with a phone camera to open the web UI directly. */
  bool qr_ok = false;
  if (page == UI_PAGE_NETWORK && !confirming && s->network.sta_connected &&
      s->network.ip[0]) {
    char url[40];
    snprintf(url, sizeof(url), "http://%s/", s->network.ip);
    bool made = last_qr_url[0] != 0;
    if (strcmp(last_qr_url, url)) {
      made = qr_make(url, 58);
      if (made) {
        lv_image_set_src(qr_img, &qr_dsc);
        strlcpy(last_qr_url, url, sizeof(last_qr_url));
      } else last_qr_url[0] = 0;
    }
    qr_ok = made && !strcmp(last_qr_url, url) && qr_dsc.header.w > 0;
  }
  if (qr_ok) {
    for (int i = 0; i < ROWS; i++) {
      lv_obj_add_flag(row_name[i], LV_OBJ_FLAG_HIDDEN);
      lv_obj_add_flag(row_value[i], LV_OBJ_FLAG_HIDDEN);
      lv_obj_add_flag(row_box[i], LV_OBJ_FLAG_HIDDEN);
    }
    int size = (int)qr_dsc.header.w;
    lv_obj_set_height(qr_label, LV_SIZE_CONTENT);
    char first[24], second[24], text[96];
    bool split = split_ip(s->network.ip, portrait ? 54 : 60, first,
                          sizeof(first), second, sizeof(second));
    if (portrait) {
      lv_obj_set_pos(qr_img, (width - size) / 2, 14);
      lv_obj_set_width(qr_label, width - 6);
      lv_obj_set_pos(qr_label, 3, 16 + size);
      if (split) snprintf(text, sizeof(text), "%s\n%s\n扫码打开", first, second);
      else snprintf(text, sizeof(text), "%s\n扫码打开", s->network.ip);
      lv_label_set_text(qr_label, text);
      center(qr_label);
    } else {
      /* The 64 px column right of the code fits a split IPv4 address. */
      lv_obj_add_flag(title, LV_OBJ_FLAG_HIDDEN);
      lv_obj_add_flag(counter, LV_OBJ_FLAG_HIDDEN);
      lv_obj_add_flag(footer, LV_OBJ_FLAG_HIDDEN);
      lv_obj_add_flag(divider, LV_OBJ_FLAG_HIDDEN);
      lv_obj_set_pos(qr_img, 1, 3);
      lv_obj_set_pos(qr_label, size + 4, 2);
      lv_obj_set_width(qr_label, width - size - 6);
      if (split) snprintf(text, sizeof(text), "扫码\n%s\n%s\n打开网页", first, second);
      else snprintf(text, sizeof(text), "扫码\n%s\n打开网页", s->network.ip);
      lv_label_set_text(qr_label, text);
      lv_obj_set_style_text_align(qr_label, LV_TEXT_ALIGN_LEFT, 0);
    }
    lv_obj_remove_flag(qr_img, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(qr_label, LV_OBJ_FLAG_HIDDEN);
  } else {
    lv_obj_add_flag(qr_img, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(qr_label, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(title, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(counter, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(footer, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(divider, LV_OBJ_FLAG_HIDDEN);
  }

  /* Footer: one short line; live status overrides the navigation hint. */
  char hint[48];
  const char *text;
  if (s->storage.awaiting_eject)
    text = portrait ? "电脑弹出" : "请在电脑安全弹出";
  else if (s->storage.mode == READER_SWITCHING)
    text = "正在切换";
  else if (s->storage.ota_active) {
    snprintf(hint, sizeof(hint), "升级%d%%", s->ota_progress);
    text = hint;
  } else if (s->storage.usb_suspended)
    text = "USB挂起";
  else if (confirming)
    text = portrait ? "中确认 左退" : "中键确认 左右取消";
  else if (page == UI_PAGE_HOME || page == UI_PAGE_MODE)
    text = portrait ? "中键切换" : "左右翻页 中键切换";
  else if (page == UI_PAGE_NETWORK) {
    if (s->network.sta_connected) {
      if (portrait)
        snprintf(hint, sizeof(hint), "信号 %ddBm", s->network.rssi_dbm);
      else if (s->network.ip[0])
        snprintf(hint, sizeof(hint), "%s", s->network.ip);
      else
        snprintf(hint, sizeof(hint), "路由器已连接");
    } else if (s->network.ap_active)
      snprintf(hint, sizeof(hint), portrait ? "%u台" : "%u台在线",
               s->network.ap_clients);
    else
      snprintf(hint, sizeof(hint), "未连接");
    text = hint;
  } else if (page == UI_PAGE_SMB) {
    text = portrait ? "中键开关"
                    : (s->smb_enabled ? "左右翻页 中键暂停"
                                      : "左右翻页 中键启用");
  } else if (page == UI_PAGE_DISPLAY || page == UI_PAGE_STORAGE ||
             page == UI_PAGE_SYSTEM) {
    text = portrait ? (focus < 0 ? "中键进入" : "中键执行")
                    : (focus < 0 ? "左右翻页 中键进入"
                                 : "左右选择 中键执行");
  } else {
    text = "左右翻页";
  }
  set(footer, text);

  if (confirming) {
    const char *action =
        page == UI_PAGE_SMB       ? (s->smb_enabled ? "暂停共享?" : "启用共享?")
        : page == UI_PAGE_STORAGE ? (focus == 0 ? "重新扫描?" : "安全移除?")
        : page == UI_PAGE_DISPLAY ? "恢复显示默认?"
                                  : (focus == 0 ? "重置网络?" : "重启设备?");
    set(confirm_text, action);
    set(confirm_hint, portrait ? "中确认 左退" : "中键确认 左右取消");
  }
}
