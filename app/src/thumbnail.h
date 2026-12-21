#ifndef PODCASTS_THUMBNAIL_H
#define PODCASTS_THUMBNAIL_H
#include "lvgl/lvgl.h"

enum { AVATAR_SIZE = 38, ART_BASE_SIZE = 256 };
/* UI thread only. A busy cache returns false so the row can retry next frame. */
bool thumbnail_show(lv_obj_t *avatar, const char *base, const char *fallback, int revision);
void thumbnail_shutdown(void);
#endif
