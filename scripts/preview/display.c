#include "app.h"
#include "ui.h"
#include "status_bar.h"
#include "radio_ui.h"
#include <string.h>

#define EXPORT __declspec(dllexport)
enum { SIDE = 360 };
static lv_color_t pixels[SIDE * SIDE], buffer[SIDE * SIDE];
static lv_indev_data_t mouse;
static bool dirty;

bool radio_ui_back(void) { return false; }
bool radio_ui_linked(void) { return true; }
bool radio_ui_connecting(void) { return false; }
int radio_ui_mode(void) { return 1; }
void radio_ui_refresh_language(void) {}
void radio_ui_restore_wifi(lv_obj_t *parent, const lv_font_t *font)
{
    (void)parent;
    (void)font;
}

static void flush(lv_disp_drv_t *driver, const lv_area_t *area, lv_color_t *colors)
{
    int width = lv_area_get_width(area);
    for (int y = area->y1; y <= area->y2; ++y) {
        memcpy(pixels + y * SIDE + area->x1, colors, width * sizeof(*colors));
        colors += width;
    }
    dirty = true;
    lv_disp_flush_ready(driver);
}

static void read_mouse(lv_indev_drv_t *driver, lv_indev_data_t *data)
{
    *data = mouse;
    ui_handle_touch(driver, data);
}

EXPORT void preview_init(void)
{
    static lv_disp_draw_buf_t draw;
    static lv_disp_drv_t display;
    static lv_indev_drv_t input;
    lv_init();
    lv_disp_draw_buf_init(&draw, buffer, NULL, SIDE * SIDE);
    lv_disp_drv_init(&display);
    display.hor_res = display.ver_res = SIDE;
    display.draw_buf = &draw;
    display.flush_cb = flush;
    lv_disp_t *lcd = lv_disp_drv_register(&display);
    lv_indev_drv_init(&input);
    input.type = LV_INDEV_TYPE_POINTER;
    input.read_cb = read_mouse;
    lv_indev_drv_register(&input);
    ui_configure_pointer(lcd, &input);
    ui_create();
    status_bar_update();
    lv_refr_now(NULL);
}

EXPORT void preview_pointer(int x, int y, int pressed)
{
    mouse.point = (lv_point_t){x, y};
    mouse.state = pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

EXPORT const void *preview_step(unsigned ms)
{
    lv_tick_inc(ms);
    ui_poll(ms);
    status_bar_update();
    lv_timer_handler();
    if (!dirty)
        return NULL;
    dirty = false;
    return pixels;
}

EXPORT void preview_scroll(int delta)
{
    lv_obj_t *obj = lv_indev_search_obj(lv_scr_act(), &mouse.point);
    while (obj && !lv_obj_has_flag(obj, LV_OBJ_FLAG_SCROLLABLE))
        obj = lv_obj_get_parent(obj);
    if (obj)
        lv_obj_scroll_to_y(obj, lv_obj_get_scroll_y(obj) + delta, LV_ANIM_OFF);
}

EXPORT int preview_done(void) { return app_exiting(); }

EXPORT const char *preview_query(void)
{
    lv_obj_t *screen = lv_scr_act();
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(screen); ++i) {
        lv_obj_t *child = lv_obj_get_child(screen, i);
        if (lv_obj_check_type(child, &lv_textarea_class))
            return lv_textarea_get_text(child);
    }
    return NULL;
}

EXPORT int preview_drag_offset(void)
{
    lv_obj_t *obj = lv_indev_get_scroll_obj(lv_indev_get_next(NULL));
    return obj ? lv_obj_get_scroll_y(obj) : 0;
}
