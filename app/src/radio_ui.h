#ifndef FIO_DISC_PODCASTS_RADIO_UI_H
#define FIO_DISC_PODCASTS_RADIO_UI_H

#include <stdbool.h>

#include "lvgl/lvgl.h"

/* Wi-Fi / Bluetooth settings pages, driven by disc-demo.sh.
 * radio_ui_open() switches to its own LVGL screen; pressing Back returns to
 * `parent`. The helper process is kept alive (both Wi-Fi and Bluetooth) so
 * the podcast app can use the network after leaving the page. */
void radio_ui_open(lv_obj_t *parent, const lv_font_t *font, bool bluetooth);
void radio_ui_restore_wifi(lv_obj_t *parent, const lv_font_t *font);
bool radio_ui_connecting(void);
bool radio_ui_back(void);
void radio_ui_poll(void);
void radio_ui_close(void);
void radio_ui_refresh_language(void);

/* 0 = helper stopped, 1 = Wi-Fi helper running, 2 = Bluetooth helper running */
int radio_ui_mode(void);
/* True while the helper reports a connected station / headphone (LINK). */
bool radio_ui_linked(void);

#endif
