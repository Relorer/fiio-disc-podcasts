#ifndef FIO_DISC_PODCASTS_UI_H
#define FIO_DISC_PODCASTS_UI_H

#include <stdbool.h>
#include <stdint.h>
#include "lvgl/lvgl.h"

void ui_add_back_arrow(lv_obj_t *screen);

/*
 * LVGL round-screen UI of fiio-disc-podcasts (360x360).
 *
 * Screens: Home (subscriptions | downloads), Podcast, Search.
 *
 * ui_poll() is called from the main loop every iteration: it advances the
 * backend, refreshes download progress and rebuilds lists when data changes.
 */

void ui_create(void);
void ui_destroy(void);
const char *ui_screen_name(void);
void ui_poll(uint32_t dt_ms);

void ui_configure_pointer(lv_disp_t *display, lv_indev_drv_t *driver);
void ui_handle_touch(lv_indev_drv_t *driver, lv_indev_data_t *data);

#endif
