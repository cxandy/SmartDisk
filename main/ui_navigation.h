#pragma once
#include <stdbool.h>
typedef enum {
  UI_PAGE_HOME,
  UI_PAGE_NETWORK,
  UI_PAGE_MODE,
  UI_PAGE_DISPLAY,
  UI_PAGE_SMB,
  UI_PAGE_STORAGE,
  UI_PAGE_SYSTEM,
  UI_PAGE_ABOUT,
  UI_PAGE_COUNT
} ui_page_t;
typedef struct {
  int page, row;
  bool editing, confirming;
} ui_navigation_t;
typedef enum {
  UI_NAV_REFRESH,
  UI_NAV_MODE,
  UI_NAV_BRIGHTNESS,
  UI_NAV_ROTATION,
  UI_NAV_MIRROR_X,
  UI_NAV_MIRROR_Y,
  UI_NAV_INVERT,
  UI_NAV_TEST,
  UI_NAV_RESET_DISPLAY,
  UI_NAV_SMB,
  UI_NAV_RESCAN,
  UI_NAV_EJECT,
  UI_NAV_RESET_WIFI,
  UI_NAV_RESTART
} ui_nav_action_t;
/* Rows are only selectable inside a page's menu; status pages have none. */
static inline int ui_nav_rows(int page) {
  return page == UI_PAGE_DISPLAY   ? 9
         : page == UI_PAGE_STORAGE ? 3
         : page == UI_PAGE_SYSTEM  ? 3
                                   : 0;
}
static inline void ui_nav_step(ui_navigation_t *n, int direction) {
  n->confirming = false;
  if (n->editing)
    n->row = (n->row + direction + ui_nav_rows(n->page)) % ui_nav_rows(n->page);
  else
    n->page = (n->page + direction + UI_PAGE_COUNT) % UI_PAGE_COUNT;
}
/* DISPLAY rows: 0 rotation, 1 brightness, 2 mirror X, 3 mirror Y, 4 invert,
 * 5 test pattern, 6 panel info, 7 reset (asks first), 8 back. */
static inline ui_nav_action_t ui_nav_confirm(ui_navigation_t *n) {
  if (n->page == UI_PAGE_SMB) {
    if (!n->confirming) {
      n->confirming = true;
      return UI_NAV_REFRESH;
    }
    n->confirming = false;
    return UI_NAV_SMB;
  }
  int rows = ui_nav_rows(n->page);
  if (!rows)
    return n->page == UI_PAGE_HOME || n->page == UI_PAGE_MODE ? UI_NAV_MODE
                                                              : UI_NAV_REFRESH;
  if (!n->editing) {
    n->editing = true;
    n->row = 0;
    return UI_NAV_REFRESH;
  }
  if (n->row == rows - 1) {
    n->editing = n->confirming = false;
    return UI_NAV_REFRESH;
  }
  if (n->page == UI_PAGE_DISPLAY) {
    if (n->row == 7) {
      if (!n->confirming) {
        n->confirming = true;
        return UI_NAV_REFRESH;
      }
      n->confirming = n->editing = false;
      return UI_NAV_RESET_DISPLAY;
    }
    const ui_nav_action_t actions[] = {
        UI_NAV_ROTATION, UI_NAV_BRIGHTNESS, UI_NAV_MIRROR_X,
        UI_NAV_MIRROR_Y, UI_NAV_INVERT,     UI_NAV_TEST,
        UI_NAV_REFRESH};
    return n->row < (int)(sizeof(actions) / sizeof(actions[0]))
               ? actions[n->row]
               : UI_NAV_REFRESH;
  }
  if (!n->confirming) {
    n->confirming = true;
    return UI_NAV_REFRESH;
  }
  n->confirming = false;
  if (n->page == UI_PAGE_STORAGE)
    return n->row == 0 ? UI_NAV_RESCAN : UI_NAV_EJECT;
  return n->row == 0 ? UI_NAV_RESET_WIFI : UI_NAV_RESTART;
}
