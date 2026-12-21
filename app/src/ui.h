#ifndef FIO_DISC_PODCASTS_UI_H
#define FIO_DISC_PODCASTS_UI_H

#include <stdbool.h>
#include <stdint.h>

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
void ui_poll(uint32_t dt_ms);

void ui_edge_swipe_progress(unsigned distance);
void ui_edge_swipe_release(bool activate);


#endif
