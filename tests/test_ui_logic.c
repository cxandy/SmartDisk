#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../main/ui_logic.h"
#include "../main/traffic_math.h"
#include "../main/ui_navigation.h"
#include "../main/contrast_logic.h"

static ui_button_state_t mode_button(void)
{
    return (ui_button_state_t){.raw=1,.stable=1,.debounce_ms=30,.is_mode=true};
}

static void geometry_tests(void)
{
    for (int rotation=0;rotation<360;rotation+=90)
        for (int mx=0;mx<2;++mx) for (int my=0;my<2;++my) {
            bool seen[UI_PANEL_WIDTH*UI_PANEL_HEIGHT]={0};
            int w=ui_canvas_swapped(rotation)?UI_PANEL_HEIGHT:UI_PANEL_WIDTH;
            int h=ui_canvas_swapped(rotation)?UI_PANEL_WIDTH:UI_PANEL_HEIGHT;
            for (int y=0;y<h;++y) for (int x=0;x<w;++x) {
                int nx,ny;
                assert(ui_native_coordinate(rotation,mx,my,x,y,&nx,&ny));
                assert(nx>=0 && nx<UI_PANEL_WIDTH && ny>=0 && ny<UI_PANEL_HEIGHT);
                assert(!seen[ny*UI_PANEL_WIDTH+nx]);
                seen[ny*UI_PANEL_WIDTH+nx]=true;
            }
            for (int i=0;i<UI_PANEL_WIDTH*UI_PANEL_HEIGHT;++i) assert(seen[i]);
            int nx,ny;
            assert(!ui_native_coordinate(rotation,mx,my,w,0,&nx,&ny));
            assert(!ui_native_coordinate(rotation,mx,my,0,h,&nx,&ny));
            assert(!ui_native_coordinate(rotation,mx,my,-1,0,&nx,&ny));
        }
    int nx,ny;
    assert(ui_native_coordinate(90,false,false,0,0,&nx,&ny) && nx==0 && ny==63);
    assert(ui_native_coordinate(90,false,false,63,127,&nx,&ny) && nx==127 && ny==0);
    assert(ui_native_coordinate(270,false,false,0,0,&nx,&ny) && nx==127 && ny==0);
    assert(ui_native_coordinate(270,false,false,63,127,&nx,&ny) && nx==0 && ny==63);
    assert(ui_native_coordinate(180,false,false,0,0,&nx,&ny) && nx==127 && ny==63);
    assert(!ui_native_coordinate(45,false,false,0,0,&nx,&ny));
    /* Mirroring is applied on the displayed canvas before rotation. */
    assert(ui_native_coordinate(0,true,false,0,5,&nx,&ny) && nx==127 && ny==5);
    assert(ui_native_coordinate(0,false,true,5,0,&nx,&ny) && nx==5 && ny==63);
}

static void contrast_tests(void)
{
    assert(contrast_percent(-5)==0);
    assert(contrast_percent(0)==0);
    assert(contrast_percent(42)==42);
    assert(contrast_percent(100)==100);
    assert(contrast_percent(150)==100);
    assert(contrast_value(0)==0);
    assert(contrast_value(100)==255);
    for (int i=1;i<=100;i++) {
        assert(contrast_value(i)>=contrast_value(i-1));
        assert(contrast_value(i)<=255);
    }
    assert(contrast_value(50)>contrast_value(10));
}

static void button_tests(void)
{
    ui_button_state_t b=mode_button();
    /* A bounced press never becomes stable, then a real short press fires once. */
    assert(ui_button_step(&b,1,300000,false)==UI_BUTTON_NONE);
    assert(ui_button_step(&b,0,310000,false)==UI_BUTTON_NONE);
    assert(ui_button_step(&b,1,320000,false)==UI_BUTTON_NONE);
    assert(ui_button_step(&b,1,350000,false)==UI_BUTTON_NONE);
    assert(ui_button_step(&b,0,400000,false)==UI_BUTTON_NONE);
    assert(ui_button_step(&b,0,430000,false)==UI_BUTTON_NONE);
    assert(ui_button_step(&b,1,500000,false)==UI_BUTTON_NONE);
    assert(ui_button_step(&b,1,530000,false)==UI_BUTTON_TOGGLE);
    assert(ui_button_step(&b,1,700000,false)==UI_BUTTON_NONE);

    /* A long adapter hold is consumed even when the app then enters WiFi. */
    assert(ui_button_step(&b,0,1000000,false)==UI_BUTTON_NONE);
    assert(ui_button_step(&b,0,1030000,false)==UI_BUTTON_NONE);
    assert(ui_button_step(&b,0,4029999,false)==UI_BUTTON_NONE);
    assert(ui_button_step(&b,0,4030000,false)==UI_BUTTON_ADAPTER);
    assert(ui_button_step(&b,0,10000000,true)==UI_BUTTON_NONE);
    assert(ui_button_step(&b,1,10100000,true)==UI_BUTTON_NONE);
    assert(ui_button_step(&b,1,10130000,true)==UI_BUTTON_NONE);

    /* In WiFi, crossing 3 s does not enter adapter mode. Reset fires at 8 s. */
    assert(ui_button_step(&b,0,11000000,true)==UI_BUTTON_NONE);
    assert(ui_button_step(&b,0,11030000,true)==UI_BUTTON_NONE);
    assert(ui_button_step(&b,0,14030000,true)==UI_BUTTON_NONE);
    assert(ui_button_step(&b,0,19029999,true)==UI_BUTTON_NONE);
    assert(ui_button_step(&b,0,19030000,true)==UI_BUTTON_RESET_NETWORK);
    assert(ui_button_step(&b,0,21030000,true)==UI_BUTTON_NONE);

    /* A key held at startup cannot reset credentials or change storage owner. */
    b=mode_button();
    assert(ui_button_step(&b,0,300000,true)==UI_BUTTON_NONE);
    assert(ui_button_step(&b,0,20000000,true)==UI_BUTTON_NONE);
    assert(ui_button_step(&b,1,21000000,true)==UI_BUTTON_NONE);
    assert(ui_button_step(&b,1,21030000,true)==UI_BUTTON_NONE);
    assert(b.armed);
    assert(ui_button_step(&b,0,22000000,true)==UI_BUTTON_NONE);
    assert(ui_button_step(&b,0,22030000,true)==UI_BUTTON_NONE);
    assert(ui_button_step(&b,1,24000000,true)==UI_BUTTON_NONE);
    assert(ui_button_step(&b,1,24030000,true)==UI_BUTTON_CANCELLED);

    /* Right / GPIO5 uses 80 ms and only navigates: no restart event. */
    b=(ui_button_state_t){.raw=1,.stable=1,.debounce_ms=80,.short_action=UI_BUTTON_NEXT};
    assert(ui_button_step(&b,1,300000,false)==UI_BUTTON_NONE);
    assert(ui_button_step(&b,0,400000,false)==UI_BUTTON_NONE);
    assert(ui_button_step(&b,0,479999,false)==UI_BUTTON_NONE);
    assert(ui_button_step(&b,0,480000,false)==UI_BUTTON_NONE);
    assert(ui_button_step(&b,1,600000,false)==UI_BUTTON_NONE);
    assert(ui_button_step(&b,1,679999,false)==UI_BUTTON_NONE);
    assert(ui_button_step(&b,1,680000,false)==UI_BUTTON_NEXT);
    assert(ui_button_step(&b,1,1000000,false)==UI_BUTTON_NONE);

    /* Left navigates backwards; center owns the established mode gesture. */
    b=(ui_button_state_t){.raw=1,.stable=1,.debounce_ms=30,.short_action=UI_BUTTON_PREV};
    assert(ui_button_step(&b,1,2000000,false)==UI_BUTTON_NONE);
    assert(ui_button_step(&b,0,2100000,false)==UI_BUTTON_NONE);
    assert(ui_button_step(&b,0,2130000,false)==UI_BUTTON_NONE);
    assert(ui_button_step(&b,1,2200000,false)==UI_BUTTON_NONE);
    assert(ui_button_step(&b,1,2230000,false)==UI_BUTTON_PREV);
    assert(ui_button_step(&b,1,2300000,false)==UI_BUTTON_NONE);
}

int main(void)
{
    ui_navigation_t nav={0};
    /* HOME: centre toggles USB/WiFi without a menu. */
    assert(ui_nav_confirm(&nav)==UI_NAV_MODE);
    ui_nav_step(&nav,-1);assert(nav.page==UI_PAGE_ABOUT&&!nav.editing);
    /* DISPLAY: enter the menu, walk the rows, confirm a reset, then leave. */
    nav.page=UI_PAGE_DISPLAY;nav.row=0;nav.editing=nav.confirming=false;
    assert(ui_nav_confirm(&nav)==UI_NAV_REFRESH&&nav.editing&&nav.row==0);
    assert(ui_nav_confirm(&nav)==UI_NAV_ROTATION);
    ui_nav_step(&nav,1);assert(ui_nav_confirm(&nav)==UI_NAV_BRIGHTNESS);
    ui_nav_step(&nav,1);assert(ui_nav_confirm(&nav)==UI_NAV_MIRROR_X);
    ui_nav_step(&nav,1);assert(ui_nav_confirm(&nav)==UI_NAV_MIRROR_Y);
    ui_nav_step(&nav,1);assert(ui_nav_confirm(&nav)==UI_NAV_INVERT);
    ui_nav_step(&nav,1);assert(ui_nav_confirm(&nav)==UI_NAV_TEST);
    ui_nav_step(&nav,1);assert(ui_nav_confirm(&nav)==UI_NAV_REFRESH);
    ui_nav_step(&nav,1);assert(ui_nav_confirm(&nav)==UI_NAV_REFRESH&&nav.confirming);
    assert(ui_nav_confirm(&nav)==UI_NAV_RESET_DISPLAY&&!nav.editing&&!nav.confirming);
    nav.editing=true;nav.row=8;
    assert(ui_nav_confirm(&nav)==UI_NAV_REFRESH&&!nav.editing);
    /* STORAGE / SYSTEM: a destructive row asks twice. */
    nav.page=UI_PAGE_SYSTEM;nav.row=0;nav.editing=nav.confirming=false;
    assert(ui_nav_confirm(&nav)==UI_NAV_REFRESH&&nav.editing);
    assert(ui_nav_confirm(&nav)==UI_NAV_REFRESH&&nav.confirming);
    ui_nav_step(&nav,1);assert(!nav.confirming);
    assert(ui_nav_confirm(&nav)==UI_NAV_REFRESH&&nav.confirming);
    assert(ui_nav_confirm(&nav)==UI_NAV_RESTART&&!nav.confirming);
    nav.page=UI_PAGE_STORAGE;nav.row=0;nav.editing=true;nav.confirming=false;
    assert(ui_nav_confirm(&nav)==UI_NAV_REFRESH&&nav.confirming);
    assert(ui_nav_confirm(&nav)==UI_NAV_RESCAN&&!nav.confirming);
    nav.row=1;assert(ui_nav_confirm(&nav)==UI_NAV_REFRESH&&nav.confirming);
    assert(ui_nav_confirm(&nav)==UI_NAV_EJECT&&!nav.confirming);
    /* SMB has no row menu: centre asks, then toggles. */
    nav.editing=false;nav.page=UI_PAGE_SMB;
    assert(ui_nav_confirm(&nav)==UI_NAV_REFRESH&&nav.confirming);
    assert(ui_nav_confirm(&nav)==UI_NAV_SMB&&!nav.confirming);
    contrast_tests();
    geometry_tests();
    button_tests();
    assert(traffic_rate(4096, 0, 500000) == 8192);
    assert(traffic_rate(4096, 4096, 500000) == 0);
    assert(traffic_rate(0, 4096, 500000) == 0);
    assert(traffic_rate(UINT64_MAX, 0, 1) == UINT32_MAX);
    puts("UI geometry: all rotations/mirrors map bijectively; OLED contrast; button timing/actions: PASS");
    return 0;
}
