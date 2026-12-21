#include "ui.h"

#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "app.h"
#include "backend.h"
#include "radio_ui.h"
#include "status_bar.h"
#include "text_keyboard.h"
#include "lvgl/src/extra/libs/sjpg/tjpgd.h"

#include "theme.h"

typedef enum {
    SCR_HOME = 0,
    SCR_PODCAST,
    SCR_SEARCH,
    SCR_EPISODE,
    SCR_UPDATES,
} screen_id;

typedef struct {
    int ep_id;
    lv_obj_t *meta;
} ep_meta_row;

typedef struct {
    int ep_id;
    lv_obj_t *meta;
} dl_row_ref;

/* fonts */
static lv_obj_t *exit_shade;
static lv_obj_t *exit_panel;
static lv_obj_t *exit_edge;
static lv_obj_t *edge_chevrons;
static int32_t edge_pull;

enum { EDGE_DIAMETER = 144 };

static lv_font_t *owned_fonts[3];
static const lv_font_t *font_small;
static const lv_font_t *font_body;
static const lv_font_t *font_title;

/* screens */
static screen_id current = SCR_HOME;
static lv_obj_t *home_screen;
static lv_obj_t *podcast_screen;
static lv_obj_t *search_screen;

/* home */
static lv_obj_t *home_tab_btn[2];
static lv_obj_t *home_list;
static int home_tab_index;
static dl_row_ref dl_rows[BACKEND_MAX_EPISODES];
static int dl_row_count;

/* podcast */
static int current_podcast_id;
static bool podcast_back_to_search;
static lv_obj_t *podcast_title;
static lv_obj_t *podcast_author;
static lv_obj_t *podcast_sub_btn;
static lv_obj_t *podcast_sub_lbl;
static lv_obj_t *podcast_list;
static lv_obj_t *podcast_filter_overlay;
static lv_obj_t *podcast_filter_field;
static text_keyboard podcast_filter_keys;
static char podcast_filter[256];
enum { EPISODE_PAGE_SIZE = 12 };
static int podcast_visible_limit;
static ep_meta_row ep_meta_rows[BACKEND_MAX_EPISODES];
static int ep_meta_count;

/* episode details */
static lv_obj_t *episode_screen;
static lv_obj_t *episode_list;
static lv_obj_t *episode_title;
static lv_obj_t *episode_description;
static screen_id episode_return_screen;

/* search */
static lv_obj_t *search_field;
static lv_obj_t *search_results;
static text_keyboard search_keys;
static bool search_waiting_for_wifi;
static lv_obj_t *search_button;

static lv_obj_t *home_wifi_icon;
static int home_wifi_color = -1;

static int last_revision = -1;

/* ------------------------------------------------------------------ */
/* Small helpers                                                       */
/* ------------------------------------------------------------------ */

static void first_utf8(const char *text, char *out, size_t out_size)
{
    if (!text || !*text || out_size < 2) {
        if (out_size)
            out[0] = '\0';
        return;
    }
    unsigned char c = (unsigned char)text[0];
    size_t length = 1;
    if ((c & 0xE0) == 0xC0)
        length = 2;
    else if ((c & 0xF0) == 0xE0)
        length = 3;
    else if ((c & 0xF8) == 0xF0)
        length = 4;
    size_t i = 0;
    for (; i < length && text[i] && i + 1 < out_size; ++i)
        out[i] = text[i];
    out[i] = '\0';
}

static void fmt_clock(int ms, char *out, size_t out_size)
{
    if (ms < 0)
        ms = 0;
    int seconds = ms / 1000;
    if (seconds >= 3600)
        snprintf(out, out_size, "%d:%02d:%02d", seconds / 3600, (seconds / 60) % 60, seconds % 60);
    else
        snprintf(out, out_size, "%d:%02d", seconds / 60, seconds % 60);
}

static void fmt_age(int days, char *out, size_t out_size)
{
    if (days <= 0)
        snprintf(out, out_size, "today");
    else if (days == 1)
        snprintf(out, out_size, "yesterday");
    else
        snprintf(out, out_size, "%d days ago", days);
}

static lv_font_t *load_ft(const char *path, uint16_t px)
{
    lv_ft_info_t info = {.name = path, .weight = px};
    if (!lv_ft_font_init(&info))
        return NULL;
    return info.font;
}

static void init_fonts(void)
{
#ifdef _WIN32
    const char *path = getenv("PODCASTS_PREVIEW_FONT");
#else
    const char *path = "/usr/project/config/fonts/SourceHanSans-Regular.ttc";
#endif
    if (path && access(path, R_OK) == 0) {
        owned_fonts[0] = load_ft(path, 14);
        owned_fonts[1] = load_ft(path, 17);
        owned_fonts[2] = load_ft(path, 20);
        for (int i = 0; i < 3; ++i)
            if (owned_fonts[i])
                owned_fonts[i]->fallback = &lv_font_montserrat_20;
    }
    font_small = owned_fonts[0] ? owned_fonts[0] : &lv_font_montserrat_14;
    font_body = owned_fonts[1] ? owned_fonts[1] : &lv_font_montserrat_14;
    font_title = owned_fonts[2] ? owned_fonts[2] : &lv_font_montserrat_20;
}

static lv_obj_t *new_screen(void)
{
    lv_obj_t *screen = lv_obj_create(NULL);
    lv_obj_clear_flag(screen, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(screen, lv_color_hex(COL_BG), 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(screen, 0, 0);
    lv_obj_set_style_pad_all(screen, 0, 0);
    lv_obj_set_style_text_color(screen, lv_color_hex(COL_TEXT), 0);
    lv_obj_set_style_text_font(screen, font_body, 0);
    return screen;
}

static lv_obj_t *make_label(lv_obj_t *parent, const char *text, const lv_font_t *font,
                            uint32_t color, lv_coord_t x, lv_coord_t y, lv_coord_t width)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
    if (width > 0) {
        lv_obj_set_size(label, width, font->line_height);
        lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
    }
    lv_obj_set_pos(label, x, y);
    return label;
}

static lv_obj_t *make_hint(lv_obj_t *list, const char *text)
{
    lv_obj_t *label = lv_label_create(list);
    lv_obj_set_width(label, 232);
    lv_obj_set_style_pad_top(label, 18, 0);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(label, font_body, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(COL_MUTED), 0);
    lv_label_set_text(label, text);
    return label;
}

static lv_obj_t *make_title(lv_obj_t *parent, const char *text)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_obj_set_size(label, 136, font_title->line_height);
    lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(label, font_title, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(COL_TEXT), 0);
    lv_obj_align(label, LV_ALIGN_TOP_MID, 0, 38);
    lv_label_set_text(label, text);
    return label;
}

static lv_obj_t *make_round_button(lv_obj_t *parent, const char *text, lv_coord_t x, lv_coord_t y,
                                   lv_coord_t w, lv_coord_t h, const lv_font_t *font, uint32_t fg,
                                   uint32_t bg, lv_event_cb_t cb, void *data)
{
    lv_obj_t *button = lv_btn_create(parent);
    lv_obj_set_size(button, w, h);
    lv_obj_set_pos(button, x, y);
    lv_obj_set_style_radius(button, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(button, lv_color_hex(bg), 0);
    lv_obj_set_style_bg_color(button, lv_color_hex(COL_ACCENT_HI), LV_STATE_PRESSED);
    lv_obj_set_style_shadow_width(button, 0, 0);
    lv_obj_set_style_pad_all(button, 0, 0);
    lv_obj_t *label = lv_label_create(button);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(fg), 0);
    lv_obj_center(label);
    if (cb)
        lv_obj_add_event_cb(button, cb, LV_EVENT_CLICKED, data);
    return button;
}

static lv_obj_t *make_icon_button(lv_obj_t *parent, const char *symbol, lv_coord_t x, lv_coord_t y,
                                  lv_coord_t size, uint32_t color, lv_event_cb_t cb, void *data)
{
    return make_round_button(parent, symbol, x, y, size, size, &lv_font_montserrat_20, color,
                             COL_CARD, cb, data);
}

static void make_search_icon(lv_obj_t *parent, lv_coord_t x, lv_coord_t y,
                             lv_coord_t size, lv_event_cb_t cb)
{
    lv_obj_t *search = make_icon_button(parent, "", x, y, size, COL_TEXT, cb, NULL);
    lv_obj_t *lens = lv_obj_create(search);
    lv_obj_remove_style_all(lens);
    lv_obj_clear_flag(lens, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(lens, 12, 12);
    lv_obj_align(lens, LV_ALIGN_CENTER, -2, -2);
    lv_obj_set_style_radius(lens, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(lens, 2, 0);
    lv_obj_set_style_border_color(lens, lv_color_hex(COL_TEXT), 0);

    static const lv_point_t handle_points[] = {{0, 0}, {5, 5}};
    lv_obj_t *handle = lv_line_create(search);
    lv_obj_clear_flag(handle, LV_OBJ_FLAG_CLICKABLE);
    lv_line_set_points(handle, handle_points, 2);
    lv_obj_set_pos(handle, size / 2 + 2, size / 2 + 2);
    lv_obj_set_style_line_width(handle, 2, 0);
    lv_obj_set_style_line_color(handle, lv_color_hex(COL_TEXT), 0);
    lv_obj_set_style_line_rounded(handle, true, 0);
}

static lv_obj_t *make_list(lv_obj_t *parent, lv_coord_t x, lv_coord_t y, lv_coord_t w)
{
    lv_obj_t *list = lv_obj_create(parent);
    lv_obj_remove_style_all(list);
    lv_obj_set_pos(list, x - 4, y);
    lv_obj_set_size(list, w + 8, 360 - y);
    lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(list, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(list, 6, 0);
    lv_obj_set_style_pad_all(list, 0, 0);
    lv_obj_set_style_pad_left(list, 4, 0);
    lv_obj_set_style_pad_right(list, 4, 0);
    /* Keep the last row fully visible above the curved edge. */
    lv_obj_set_style_pad_bottom(list, 75, 0);
    lv_obj_set_scroll_dir(list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(list, LV_SCROLLBAR_MODE_AUTO);
    return list;
}

static lv_obj_t *make_row(lv_obj_t *list, lv_coord_t height, lv_event_cb_t cb, void *data)
{
    lv_obj_t *row = lv_btn_create(list);
    lv_obj_set_width(row, lv_pct(100));
    lv_obj_set_height(row, height);
    lv_obj_set_style_bg_color(row, lv_color_hex(COL_CARD), 0);
    lv_obj_set_style_bg_color(row, lv_color_hex(COL_CARD_HI), LV_STATE_PRESSED);
    lv_obj_set_style_bg_color(row, lv_color_hex(COL_CARD_HI), LV_STATE_DISABLED);
    lv_obj_set_style_radius(row, 16, 0);
    lv_obj_set_style_shadow_width(row, 0, 0);
    lv_obj_set_style_pad_all(row, 0, 0);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    if (cb)
        lv_obj_add_event_cb(row, cb, LV_EVENT_CLICKED, data);
    return row;
}

static size_t read_avatar_jpeg(JDEC *decoder, uint8_t *buffer, size_t count)
{
    FILE *file = decoder->device;
    if (buffer)
        return fread(buffer, 1, count, file);
    return fseek(file, (long)count, SEEK_CUR) == 0 ? count : 0;
}

static uint32_t avatar_png_dimension(const uint8_t *bytes)
{
    return (uint32_t)bytes[0] << 24 | (uint32_t)bytes[1] << 16 |
           (uint32_t)bytes[2] << 8 | bytes[3];
}

static bool avatar_image_dimensions(const char *path, uint32_t *width, uint32_t *height)
{
    // LVGL 8 stores image dimensions in 11-bit fields. Use the actual dimensions
    // when sampling file-backed artwork, which is often 3000 x 3000.
    FILE *file = fopen(path + 2, "rb"); // Strip the LVGL stdio drive prefix.
    if (!file)
        return false;
    uint8_t header[24];
    bool ok = false;
    if (fread(header, 1, sizeof(header), file) == sizeof(header)) {
        if (memcmp(header, "\x89PNG\r\n\x1a\n", 8) == 0 && memcmp(header + 12, "IHDR", 4) == 0) {
            *width = avatar_png_dimension(header + 16);
            *height = avatar_png_dimension(header + 20);
            ok = true;
        } else if (header[0] == 0xff && header[1] == 0xd8) {
            uint32_t workspace[1024];
            JDEC decoder;
            rewind(file);
            if (jd_prepare(&decoder, read_avatar_jpeg, workspace, sizeof(workspace), file) == JDR_OK) {
                *width = decoder.width;
                *height = decoder.height;
                ok = true;
            }
        }
    }
    fclose(file);
    return ok;
}

static lv_img_dsc_t *load_avatar_image(const char *path, lv_coord_t size)
{
    uint32_t width, height;
    if (!avatar_image_dimensions(path, &width, &height) || !width || !height ||
        width > 9000000 / height)
        return NULL;

    const uint32_t crop = LV_MIN(width, height);
    const uint32_t left = (width - crop) / 2;
    const uint32_t top = (height - crop) / 2;

    lv_img_decoder_dsc_t decoder;
    if (lv_img_decoder_open(&decoder, path, lv_color_black(), 0) != LV_RES_OK)
        return NULL;

    lv_img_dsc_t *thumbnail = lv_img_buf_alloc(size, size, LV_IMG_CF_TRUE_COLOR_ALPHA);
    // The JPEG decoder exposes scanlines, which LVGL cannot zoom directly.
    const bool streamed = decoder.img_data == NULL;
    const size_t stride = streamed ? sizeof(lv_color_t) : LV_IMG_PX_SIZE_ALPHA_BYTE;
    uint8_t *scanline = streamed ? lv_mem_alloc(crop * stride) : NULL;
    if (!thumbnail || (streamed && !scanline))
        goto fail;

    for (lv_coord_t y = 0; y < size; ++y) {
        const lv_coord_t source_y = top + (2 * y + 1) * crop / (2 * size);
        const uint8_t *row;
        if (streamed) {
            if (lv_img_decoder_read_line(&decoder, left, source_y, crop, scanline) != LV_RES_OK)
                goto fail;
            row = scanline;
        } else {
            row = decoder.img_data + (source_y * width + left) * stride;
        }
        for (lv_coord_t x = 0; x < size; ++x) {
            const lv_coord_t source_x = (2 * x + 1) * crop / (2 * size);
            const uint8_t *pixel = row + source_x * stride;
            lv_color_t color;
            memcpy(&color, pixel, sizeof(color));
            lv_img_buf_set_px_color(thumbnail, x, y, color);
            lv_img_buf_set_px_alpha(thumbnail, x, y, streamed ? LV_OPA_COVER :
                                    pixel[LV_IMG_PX_SIZE_ALPHA_BYTE - 1]);
        }
    }
    lv_mem_free(scanline);
    lv_img_decoder_close(&decoder);
    return thumbnail;

fail:
    if (thumbnail)
        lv_img_buf_free(thumbnail);
    lv_mem_free(scanline);
    lv_img_decoder_close(&decoder);
    return NULL;
}

static void delete_avatar_image(lv_event_t *event)
{
    lv_img_dsc_t *thumbnail = lv_event_get_user_data(event);
    lv_img_cache_invalidate_src(thumbnail);
    lv_img_buf_free(thumbnail);
}

static void make_avatar(lv_obj_t *parent, const podcast_t *podcast, const episode_t *episode, lv_coord_t size,
                        lv_coord_t x, lv_coord_t y, const lv_font_t *font)
{
    lv_obj_t *avatar = lv_obj_create(parent);
    lv_obj_remove_style_all(avatar);
    lv_obj_clear_flag(avatar, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(avatar, size, size);
    lv_obj_set_pos(avatar, x, y);
    lv_obj_set_style_radius(avatar, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(avatar, lv_color_hex(podcast->color), 0);
    lv_obj_set_style_bg_opa(avatar, LV_OPA_COVER, 0);
    lv_obj_set_style_clip_corner(avatar, true, 0);
    char path[512];
    lv_img_dsc_t *thumbnail = NULL;
    if (backend_artwork_path(podcast, episode, path, sizeof(path)))
        thumbnail = load_avatar_image(path, size);
    if (!thumbnail && episode && backend_artwork_path(podcast, NULL, path, sizeof(path)))
        thumbnail = load_avatar_image(path, size);
    if (thumbnail) {
        lv_obj_t *image = lv_img_create(avatar);
        lv_img_set_src(image, thumbnail);
        lv_obj_center(image);
        lv_obj_add_event_cb(image, delete_avatar_image, LV_EVENT_DELETE, thumbnail);
        return;
    }
    char initial[8];
    first_utf8(podcast->title, initial, sizeof(initial));
    lv_obj_t *label = lv_label_create(avatar);
    lv_label_set_text(label, initial);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(COL_INK), 0);
    lv_obj_center(label);
}

/* ------------------------------------------------------------------ */
/* Text composers for dynamic rows                                     */
/* ------------------------------------------------------------------ */

static void episode_meta(const episode_t *ep, char *out, size_t out_size, uint32_t *color)
{
    char dur[16];
    char age[32];
    fmt_clock(ep->duration_s * 1000, dur, sizeof(dur));
    fmt_age(ep->pub_days_ago, age, sizeof(age));

    switch (ep->dl) {
    case DL_QUEUED:
        snprintf(out, out_size, "Queued · %s", dur);
        *color = COL_MUTED;
        break;
    case DL_DOWNLOADING:
        snprintf(out, out_size, "Downloading… %d%%", ep->progress);
        *color = COL_ACCENT;
        break;
    case DL_ERROR:
        snprintf(out, out_size, "Download failed · %s", dur);
        *color = COL_ERR;
        break;
    default:
        snprintf(out, out_size, "%s · %s", dur, age);
        *color = COL_MUTED;
        break;
    }
}

static void download_meta(const episode_t *ep, char *out, size_t out_size, uint32_t *color)
{
    char dur[16];
    fmt_clock(ep->duration_s * 1000, dur, sizeof(dur));
    switch (ep->dl) {
    case DL_QUEUED:
        snprintf(out, out_size, "Queued");
        *color = COL_MUTED;
        break;
    case DL_DOWNLOADING:
        snprintf(out, out_size, "Downloading… %d%%", ep->progress);
        *color = COL_ACCENT;
        break;
    case DL_DONE:
        snprintf(out, out_size, backend_episode_has_transcript(ep) ? "Transcript on card · %s" : "Downloaded · %s", dur);
        *color = COL_OK;
        break;
    case DL_ERROR:
        snprintf(out, out_size, "Failed · tap to retry");
        *color = COL_ERR;
        break;
    default:
        snprintf(out, out_size, "Not downloaded");
        *color = COL_MUTED;
        break;
    }
}

static const char *dl_symbol(download_state state)
{
    switch (state) {
    case DL_QUEUED:
    case DL_DOWNLOADING:
        return LV_SYMBOL_CLOSE;
    case DL_DONE:
        return LV_SYMBOL_TRASH;
    case DL_ERROR:
        return LV_SYMBOL_REFRESH;
    case DL_NONE:
    default:
        return LV_SYMBOL_DOWNLOAD;
    }
}

static uint32_t dl_symbol_color(download_state state)
{
    switch (state) {
    case DL_DOWNLOADING:
        return COL_ACCENT;
    case DL_DONE:
        return COL_OK;
    case DL_ERROR:
        return COL_ERR;
    case DL_QUEUED:
    case DL_NONE:
    default:
        return COL_TEXT;
    }
}

/* ------------------------------------------------------------------ */
/* Playback glue                                                       */
/* ------------------------------------------------------------------ */

static void render_home(void);
static void render_podcast(void);
static void render_search_results(const char *query);
static void home_show(void);
static void podcast_show(void);
static void search_show(void);
static void search_show_keyboard(bool show);

/* ------------------------------------------------------------------ */
/* Navigation                                                          */
/* ------------------------------------------------------------------ */

static void home_show(void)
{
    render_home();
    current = SCR_HOME;
    lv_scr_load(home_screen);
}

static lv_obj_t *updates_screen, *updates_list, *version_label;
static int release_index = -1;
static bool redraw_updates;
static int last_percent;
static const char *last_status;

static void updates_back(lv_event_t *e)
{
    (void)e;
    if (release_index >= 0) {
        release_index = -1;
        redraw_updates = true;
    } else
        home_show();
}

static void updates_open(lv_event_t *e)
{
    (void)e;
    if (!updates_screen) {
        updates_screen = new_screen();
        make_title(updates_screen, "Updates");
        updates_list = make_list(updates_screen, 55, 80, 250);
        ui_add_back_arrow(updates_screen);
    }
    release_index = -1;
    redraw_updates = true;
    backend_check_updates();
    current = SCR_UPDATES;
    lv_scr_load(updates_screen);
}

static void release_clicked(lv_event_t *e)
{
    release_index = (int)(intptr_t)lv_event_get_user_data(e);
    redraw_updates = true;
}

static void install_clicked(lv_event_t *e)
{
    (void)e;
    backend_install_update(release_index);
    release_index = -1;
    redraw_updates = true;
}

static void render_updates(void)
{
    const updates_t *u = backend_updates();
    if (!redraw_updates && last_percent == u->percent && last_status == u->status)
        return;
    redraw_updates = false;
    last_percent = u->percent;
    last_status = u->status;
    lv_obj_clean(updates_list);
    lv_obj_scroll_to_y(updates_list, 0, LV_ANIM_OFF);
    make_hint(updates_list, "Current v" APP_VERSION);
    if (u->status) {
        char status[96];
        if (u->busy && u->percent > 0)
            snprintf(status, sizeof(status), "%s %d%%", u->status, u->percent);
        else
            snprintf(status, sizeof(status), "%s", u->status);
        make_hint(updates_list, status);
        if (u->busy || u->installed)
            return;
    }
    if (release_index >= 0 && release_index < u->count) {
        const release_t *r = &u->items[release_index];
        char title[64];
        snprintf(title, sizeof(title), "%s%s", r->available ? "Install " : "", r->tag);
        lv_obj_t *row = make_row(updates_list, 48, r->available ? install_clicked : NULL, NULL);
        lv_obj_center(make_label(row, title, font_body, r->available ? COL_ACCENT : COL_TEXT, 0, 0, 0));
        make_hint(updates_list, r->notes[0] ? r->notes : "No release notes.");
        return;
    }
    for (int i = 0; i < u->count; ++i) {
        const release_t *r = &u->items[i];
        lv_obj_t *row = make_row(updates_list, 50, release_clicked, (void *)(intptr_t)i);
        lv_obj_center(make_label(row, r->tag, font_body, r->available ? COL_ACCENT : COL_TEXT, 0, 0, 0));
        if (r->available || !strcmp(r->tag, "v" APP_VERSION)) {
            lv_obj_t *mark = make_label(row, r->available ? LV_SYMBOL_DOWNLOAD : LV_SYMBOL_OK,
                                        &lv_font_montserrat_14, r->available ? COL_ACCENT : COL_EDGE, 0, 0, 0);
            lv_obj_align(mark, LV_ALIGN_RIGHT_MID, -16, 0);
        }
    }
}

static void podcast_show(void)
{
    render_podcast();
    current = SCR_PODCAST;
    lv_scr_load(podcast_screen);
}

static void podcast_open(int podcast_id, bool from_search)
{
    current_podcast_id = podcast_id;
    podcast_visible_limit = EPISODE_PAGE_SIZE;
    podcast_filter[0] = 0;
    lv_obj_add_flag(podcast_filter_overlay, LV_OBJ_FLAG_HIDDEN);
    lv_obj_scroll_to_y(podcast_list, 0, LV_ANIM_OFF);
    backend_refresh_feed(podcast_id);
    podcast_back_to_search = from_search;
    podcast_show();
}

static void search_show(void)
{
    search_show_keyboard(false);
    lv_textarea_set_cursor_pos(search_field, LV_TEXTAREA_CURSOR_LAST);
    render_search_results(lv_textarea_get_text(search_field));
    current = SCR_SEARCH;
    lv_scr_load(search_screen);
}

/* ------------------------------------------------------------------ */
/* Home screen                                                         */
/* ------------------------------------------------------------------ */

static void home_search_clicked(lv_event_t *e)
{
    (void)e;
    search_waiting_for_wifi = false;
    lv_textarea_set_text(search_field, "");
    search_show();
    search_show_keyboard(true);
}

static void home_tab_clicked(lv_event_t *e)
{
    home_tab_index = (int)(intptr_t)lv_event_get_user_data(e);
    render_home();
}

static void podcast_row_clicked(lv_event_t *e)
{
    int id = (int)(intptr_t)lv_event_get_user_data(e);
    podcast_open(id, false);
}

static void episode_back_clicked(lv_event_t *e)
{
    (void)e;
    current = episode_return_screen;
    lv_scr_load(current == SCR_PODCAST ? podcast_screen : home_screen);
    last_revision = -1;
}

static void format_episode_description(char *out, const char *description)
{
    char *start = out;
    while (*description) {
        if (*description == '<') {
            const char *end = strchr(description, '>');
            if (end) {
                size_t len = strcspn(description + 1, " />\t\r\n");
                bool line_break = (len == 2 && strncmp(description + 1, "br", len) == 0) ||
                                  (len == 2 && strncmp(description + 1, "li", len) == 0) ||
                                  strncmp(description, "</p>", 4) == 0 ||
                                  strncmp(description, "</div>", 6) == 0;
                if (line_break && out > start && out[-1] != '\n')
                    *out++ = '\n';
                description = end + 1;
                continue;
            }
        }
        if (*description == '&') {
            static const struct { const char *entity; const char *text; } entities[] = {
                {"&amp;", "&"}, {"&lt;", "<"}, {"&gt;", ">"}, {"&quot;", "\""},
                {"&apos;", "'"}, {"&#39;", "'"}, {"&nbsp;", " "}, {"&#160;", " "},
                {"&mdash;", "—"}, {"&ndash;", "–"}, {"&hellip;", "…"},
            };
            bool matched = false;
            for (size_t i = 0; i < sizeof(entities) / sizeof(entities[0]); ++i) {
                const size_t length = strlen(entities[i].entity);
                if (strncmp(description, entities[i].entity, length) != 0)
                    continue;
                const size_t bytes = strlen(entities[i].text);
                memcpy(out, entities[i].text, bytes);
                out += bytes;
                description += length;
                matched = true;
                break;
            }
            if (matched)
                continue;
        }
        char c = *description++;
        if (c == '\r' || c == '\t')
            c = ' ';
        if (c == ' ' && (out == start || out[-1] == ' ' || out[-1] == '\n'))
            continue;
        *out++ = c;
    }
    while (out > start && (out[-1] == ' ' || out[-1] == '\n'))
        --out;
    *out = 0;
}

static void episode_row_clicked(lv_event_t *e)
{
    int id = (int)(intptr_t)lv_event_get_user_data(e);
    const episode_t *ep = backend_episode_by_id(id);
    if (!ep)
        return;

    lv_label_set_text(episode_title, ep->title);
    const char *source = backend_episode_description(ep);
    char *description = lv_mem_alloc(strlen(source) + 1);
    if (description) {
        format_episode_description(description, source);
        lv_label_set_text(episode_description, *description ? description : "No description available.");
        lv_mem_free(description);
    } else {
        lv_label_set_text(episode_description, source);
    }
    lv_obj_update_layout(episode_list);
    lv_obj_scroll_to_y(episode_list, 0, LV_ANIM_OFF);
    episode_return_screen = current;
    current = SCR_EPISODE;
    lv_scr_load(episode_screen);
}

static void episode_dl_clicked(lv_event_t *e)
{
    int id = (int)(intptr_t)lv_event_get_user_data(e);
    backend_toggle_download(id);
}

static void render_home(void)
{
    for (int i = 0; i < 2; ++i) {
        bool selected = i == home_tab_index;
        lv_obj_set_style_bg_color(home_tab_btn[i], lv_color_hex(selected ? COL_ACCENT : COL_CARD), 0);
        lv_obj_t *label = lv_obj_get_child(home_tab_btn[i], 0);
        lv_obj_set_style_text_color(label, lv_color_hex(selected ? COL_INK : COL_MUTED), 0);
    }
    lv_obj_clean(home_list);
    dl_row_count = 0;

    if (home_tab_index == 0) {
        int shown = 0;
        for (int i = 0; i < backend_podcast_count(); ++i) {
            podcast_t *p = backend_podcast_at(i);
            if (!p || !p->subscribed)
                continue;
            ++shown;
            lv_obj_t *row = make_row(home_list, LV_MAX(54, 13 + font_body->line_height + font_small->line_height), podcast_row_clicked, (void *)(intptr_t)p->id);
            make_avatar(row, p, NULL, 38, 10, 8, font_title);
            make_label(row, p->title, font_body, COL_TEXT, 58, 6, 197);
            make_label(row, p->author, font_small, COL_MUTED, 58, 8 + font_body->line_height, 197);
        }
        if (shown == 0) {
            make_hint(home_list, "No subscriptions yet.\nTap Search to find a podcast.");
        }
        return;
    }

    int shown = 0;
    for (int i = 0; i < backend_podcast_count(); ++i) {
        podcast_t *p = backend_podcast_at(i);
        if (!p)
            continue;
        for (int j = 0; j < backend_episode_count(p->id); ++j) {
            episode_t *ep = backend_episode_at(p->id, j);
            if (!ep || ep->dl == DL_NONE)
                continue;
            ++shown;
            lv_obj_t *row = make_row(home_list, LV_MAX(54, 13 + font_body->line_height + font_small->line_height),
                                     episode_row_clicked, (void *)(intptr_t)ep->id);
            make_avatar(row, p, ep, 38, 10, 8, font_title);
            make_label(row, ep->title, font_body, COL_TEXT, 58, 5, 151);
            char meta[96];
            uint32_t color = COL_MUTED;
            download_meta(ep, meta, sizeof(meta), &color);
            lv_obj_t *label = make_label(row, meta, font_small, color, 58, 7 + font_body->line_height, 151);
            if (ep->dl == DL_DOWNLOADING && dl_row_count < BACKEND_MAX_EPISODES) {
                dl_row_ref *ref = &dl_rows[dl_row_count++];
                ref->ep_id = ep->id;
                ref->meta = label;
            }
            make_round_button(row, dl_symbol(ep->dl), 219, 7, 40, 40, &lv_font_montserrat_14,
                              dl_symbol_color(ep->dl), COL_CARD_HI, episode_dl_clicked,
                              (void *)(intptr_t)ep->id);
        }
    }
    if (shown == 0)
        make_hint(home_list, "No downloads yet.\nOpen a podcast and select an episode.");
    else
        make_hint(home_list, "To listen, open the Podcasts folder in the built-in player.");
}

/* ------------------------------------------------------------------ */
/* Podcast screen                                                      */
/* ------------------------------------------------------------------ */

static void podcast_back_clicked(lv_event_t *e)
{
    (void)e;
    if (!lv_obj_has_flag(podcast_filter_overlay, LV_OBJ_FLAG_HIDDEN)) {
        lv_obj_add_flag(podcast_filter_overlay, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    if (podcast_back_to_search) {
        search_show();
    } else {
        home_show();
    }
}

// Rotate the rendered line in memory, even on displays without layer transforms.
static void draw_vertical(lv_obj_t *canvas, lv_color_t *rotated, int width, int height,
                          const char *text, uint32_t fg, uint32_t bg)
{
    const lv_font_t *font = &lv_font_montserrat_14;
    lv_color_t *line = lv_mem_alloc(width * height * sizeof(*line));
    if (!line)
        return;
    lv_canvas_set_buffer(canvas, line, width, height, LV_IMG_CF_TRUE_COLOR);
    lv_canvas_fill_bg(canvas, lv_color_hex(bg), LV_OPA_COVER);
    lv_draw_label_dsc_t style;
    lv_draw_label_dsc_init(&style);
    style.font = font;
    style.color = lv_color_hex(fg);
    style.align = LV_TEXT_ALIGN_CENTER;
    lv_canvas_draw_text(canvas, 0, (height - font->line_height) / 2, width, &style, text);
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x)
            rotated[x * height + (height - 1 - y)] = line[y * width + x];
    lv_canvas_set_buffer(canvas, rotated, height, width, LV_IMG_CF_TRUE_COLOR);
    lv_mem_free(line);
}

static void draw_version(bool highlight)
{
    enum { height = 20, max_width = 16 * sizeof(APP_VERSION) };
    static lv_color_t rotated[max_width * height];
    static int previous = -1;
    if (previous == highlight && lv_canvas_get_img(version_label)->data == (uint8_t *)rotated)
        return;
    int width = lv_txt_get_width(APP_VERSION, sizeof(APP_VERSION) - 1, &lv_font_montserrat_14,
                                 0, LV_TEXT_FLAG_NONE) + 4;
    if (width <= max_width) {
        draw_vertical(version_label, rotated, width, height, APP_VERSION,
                      highlight ? COL_ACCENT : COL_EDGE, COL_BG);
        previous = highlight;
    }
}

static void draw_subscription(bool subscribed)
{
    enum { width = 96, height = 18 };
    static lv_color_t rotated[width * height];
    static int previous = -1;
    if (previous == subscribed && lv_canvas_get_img(podcast_sub_lbl)->data == (uint8_t *)rotated)
        return;
    draw_vertical(podcast_sub_lbl, rotated, width, height,
                  subscribed ? "Subscribed" : "Subscribe",
                  subscribed ? COL_EDGE : COL_ACCENT, COL_BG);
    lv_obj_center(podcast_sub_lbl);
    previous = subscribed;
}

static void podcast_subscribe_clicked(lv_event_t *e)
{
    (void)e;
    podcast_t *p = backend_podcast_by_id(current_podcast_id);
    if (!p)
        return;
    backend_subscribe(p->id, !p->subscribed);
    render_podcast();
}

static uint32_t fold_episode_character(uint32_t character)
{
    if ((character >= 'A' && character <= 'Z') ||
        (character >= 0x410 && character <= 0x42f))
        return character + 32;
    return character == 0x401 ? 0x451 : character;
}

static bool episode_contains(const char *text, const char *query)
{
    if (!*query)
        return true;
    for (uint32_t start = 0; text[start]; _lv_txt_encoded_next(text, &start)) {
        uint32_t position = start;
        uint32_t needle = 0;
        while (text[position] && query[needle]) {
            if (fold_episode_character(_lv_txt_encoded_next(text, &position)) !=
                fold_episode_character(_lv_txt_encoded_next(query, &needle)))
                break;
            if (!query[needle])
                return true;
        }
    }
    return false;
}

static void podcast_load_more(lv_event_t *e)
{
    (void)e;
    lv_coord_t scroll = lv_obj_get_scroll_y(podcast_list);
    podcast_visible_limit += EPISODE_PAGE_SIZE;
    render_podcast();
    lv_obj_update_layout(podcast_list);
    lv_obj_scroll_to_y(podcast_list, scroll, LV_ANIM_OFF);
}

static void podcast_filter_open(lv_event_t *e)
{
    (void)e;
    lv_textarea_set_text(podcast_filter_field, podcast_filter);
    lv_obj_clear_flag(podcast_filter_overlay, LV_OBJ_FLAG_HIDDEN);
}

static void podcast_filter_apply(lv_event_t *e)
{
    (void)e;
    snprintf(podcast_filter, sizeof(podcast_filter), "%s", lv_textarea_get_text(podcast_filter_field));
    lv_obj_add_flag(podcast_filter_overlay, LV_OBJ_FLAG_HIDDEN);
    podcast_visible_limit = EPISODE_PAGE_SIZE;
    render_podcast();
    lv_obj_scroll_to_y(podcast_list, 0, LV_ANIM_OFF);
}

static void podcast_filter_cancel(lv_event_t *e)
{
    (void)e;
    lv_obj_add_flag(podcast_filter_overlay, LV_OBJ_FLAG_HIDDEN);
}

static void render_podcast(void)
{
    podcast_t *p = backend_podcast_by_id(current_podcast_id);
    if (!p) {
        home_show();
        return;
    }
    lv_label_set_text(podcast_title, p->title);
    char sub[160];
    snprintf(sub, sizeof(sub), "%s · %d episodes", p->author, backend_episode_count(p->id));
    lv_label_set_text(podcast_author, sub);

    draw_subscription(p->subscribed);

    lv_obj_clean(podcast_list);
    ep_meta_count = 0;

    int count = backend_episode_count(p->id);
    int shown = 0;
    bool more = false;
    for (int i = 0; i < count; ++i) {
        episode_t *ep = backend_episode_at(p->id, i);
        if (!ep || (!episode_contains(ep->title, podcast_filter) &&
                    !episode_contains(backend_episode_description(ep), podcast_filter)))
            continue;
        if (shown == podcast_visible_limit) {
            more = true;
            break;
        }
        ++shown;
        lv_obj_t *row = make_row(podcast_list, LV_MAX(62, 16 + font_body->line_height + font_small->line_height), episode_row_clicked, (void *)(intptr_t)ep->id);
        make_label(row, ep->title, font_body, COL_TEXT, 14, 8, 209);
        char meta[96];
        uint32_t color = COL_MUTED;
        episode_meta(ep, meta, sizeof(meta), &color);
        lv_obj_t *label = make_label(row, meta, font_small, color, 14, 10 + font_body->line_height, 209);
        if (ep->dl == DL_DOWNLOADING && ep_meta_count < BACKEND_MAX_EPISODES) {
            ep_meta_rows[ep_meta_count].ep_id = ep->id;
            ep_meta_rows[ep_meta_count].meta = label;
            ++ep_meta_count;
        }
        make_round_button(row, dl_symbol(ep->dl), 230, 9, 42, 42, &lv_font_montserrat_14,
                          dl_symbol_color(ep->dl), COL_CARD_HI, episode_dl_clicked,
                          (void *)(intptr_t)ep->id);
    }
    const char *status = backend_feed_status(p->id);
    if (more) {
        lv_obj_t *row = make_row(podcast_list, 46, podcast_load_more, NULL);
        lv_obj_t *label = make_label(row, LV_SYMBOL_DOWN "  Load more", font_body, COL_ACCENT, 0, 0, 180);
        lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_center(label);
    } else if (count == 0) {
        make_hint(podcast_list, status ? status : "No episodes yet.");
    } else if (shown == 0) {
        make_hint(podcast_list, "No matching episodes.");
    }
}

/* ------------------------------------------------------------------ */
/* Search screen                                                       */
/* ------------------------------------------------------------------ */

static void search_row_clicked(lv_event_t *e)
{
    int id = (int)(intptr_t)lv_event_get_user_data(e);
    podcast_open(id, true);
}

static void render_search_results(const char *query)
{
    lv_obj_clean(search_results);
    if (search_waiting_for_wifi) {
        make_hint(search_results, "Connecting to Wi-Fi…");
        return;
    }
    int ids[BACKEND_MAX_RESULTS];
    int count = backend_search(query ? query : "", ids, BACKEND_MAX_RESULTS);
    const char *status = backend_search_status();
    if (!count) {
        make_hint(search_results, query && *query ?
                  (status ? status : "No results.") :
                  "Enter a podcast title or author.");
        return;
    }
    for (int i = 0; i < count; ++i) {
        podcast_t *p = backend_podcast_by_id(ids[i]);
        if (!p)
            continue;
        lv_obj_t *row = make_row(search_results, LV_MAX(54, 13 + font_body->line_height + font_small->line_height), search_row_clicked, (void *)(intptr_t)p->id);
        make_avatar(row, p, NULL, 38, 10, 8, font_title);
        make_label(row, p->title, font_body, COL_TEXT, 58, 6, 197);
        make_label(row, p->author, font_small, COL_MUTED, 58, 8 + font_body->line_height, 197);
    }
}

static void search_show_keyboard(bool show)
{
    if (show) {
        lv_obj_clear_flag(search_keys.matrix, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(search_button, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(search_results, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(search_keys.matrix, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(search_button, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(search_results, LV_OBJ_FLAG_HIDDEN);
    }
}

static void search_run(void)
{
    const char *query = lv_textarea_get_text(search_field);
    if (!query[0])
        return;
    search_show_keyboard(false);
    search_waiting_for_wifi = radio_ui_connecting();
    if (!search_waiting_for_wifi)
        backend_request_search(query);
    render_search_results(query);
}

static void search_field_clicked(lv_event_t *e)
{
    (void)e;
    search_show_keyboard(true);
}

static void search_field_ready(lv_event_t *e)
{
    (void)e;
    search_run();
}

static void search_field_cancel(lv_event_t *e)
{
    (void)e;
    search_show_keyboard(false);
}

static void search_button_clicked(lv_event_t *e)
{
    (void)e;
    search_run();
}

/* ------------------------------------------------------------------ */
/* Player screen                                                       */
/* ------------------------------------------------------------------ */

static void cancel_exit(lv_event_t *event)
{
    (void)event;
    lv_obj_add_flag(exit_shade, LV_OBJ_FLAG_HIDDEN);
}

static void confirm_exit(lv_event_t *event)
{
    (void)event;
    app_request_exit();
}

static void set_edge_pull(void *object, int32_t pull)
{
    edge_pull = pull;
    lv_obj_set_x(object, pull - EDGE_DIAMETER);
    lv_obj_set_x(edge_chevrons, EDGE_DIAMETER - pull / 2 - 9);
    if (pull >= 14)
        lv_obj_clear_flag(edge_chevrons, LV_OBJ_FLAG_HIDDEN);
    else
        lv_obj_add_flag(edge_chevrons, LV_OBJ_FLAG_HIDDEN);
}

static void hide_edge(lv_anim_t *animation)
{
    (void)animation;
    lv_obj_add_flag(exit_edge, LV_OBJ_FLAG_HIDDEN);
}

static void ui_edge_swipe_progress(unsigned distance)
{
    // Only the home exit gesture needs the large animated overlay.
    if (lv_scr_act() != home_screen || (!distance && !edge_pull))
        return;
    lv_anim_del(exit_edge, set_edge_pull);
    if (!distance) {
        set_edge_pull(exit_edge, 0);
        lv_obj_add_flag(exit_edge, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    /* Resistance increases as the tab approaches its maximum pull. */
    set_edge_pull(exit_edge, 64 * distance / (distance + 64));
    lv_obj_clear_flag(exit_edge, LV_OBJ_FLAG_HIDDEN);
}

static void navigate_back(lv_event_t *event)
{
    (void)event;
    if (!lv_obj_has_flag(exit_shade, LV_OBJ_FLAG_HIDDEN))
        cancel_exit(NULL);
    else if (radio_ui_back())
        return;
    else if (current == SCR_UPDATES)
        updates_back(NULL);
    else if (current == SCR_EPISODE)
        episode_back_clicked(NULL);
    else if (current == SCR_PODCAST)
        podcast_back_clicked(NULL);
    else if (current == SCR_SEARCH) {
        if (lv_obj_has_flag(search_keys.matrix, LV_OBJ_FLAG_HIDDEN) || !lv_textarea_get_text(search_field)[0])
            home_show();
        else
            search_field_cancel(NULL);
    } else
        lv_obj_clear_flag(exit_shade, LV_OBJ_FLAG_HIDDEN);
}

static bool ui_back_on_swipe(void)
{
    if (lv_scr_act() == home_screen)
        return false;
    navigate_back(NULL);
    return true;
}

void ui_add_back_arrow(lv_obj_t *screen)
{
    static const lv_point_t arrow[] = {
        {3, 0}, {0, 17}, {3, 34}
    };
    lv_obj_t *hit = lv_obj_create(screen);
    lv_obj_remove_style_all(hit);
    lv_obj_set_size(hit, 25, 82);
    lv_obj_align(hit, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_clear_flag(hit, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(hit, navigate_back, LV_EVENT_CLICKED, NULL);
    lv_obj_t *line = lv_line_create(hit);
    lv_line_set_points(line, arrow, sizeof(arrow) / sizeof(arrow[0]));
    lv_obj_set_pos(line, 7, 24);
    lv_obj_set_style_line_width(line, 2, 0);
    lv_obj_set_style_line_rounded(line, true, 0);
    lv_obj_set_style_line_color(line, lv_color_hex(COL_EDGE), 0);
    lv_obj_clear_flag(line, LV_OBJ_FLAG_CLICKABLE);
}

static void ui_edge_swipe_release(bool activate)
{
    if (activate)
        navigate_back(NULL);
    if (!edge_pull)
        return;

    lv_anim_t animation;
    lv_anim_init(&animation);
    lv_anim_set_var(&animation, exit_edge);
    lv_anim_set_exec_cb(&animation, set_edge_pull);
    lv_anim_set_values(&animation, edge_pull, 0);
    lv_anim_set_time(&animation, 300);
    lv_anim_set_path_cb(&animation, lv_anim_path_overshoot);
    lv_anim_set_ready_cb(&animation, hide_edge);
    lv_anim_start(&animation);
}

void ui_handle_touch(lv_indev_drv_t *driver, lv_indev_data_t *data)
{
    enum {
        screen_size = 360,
        EDGE_WIDTH = 25,
        BACK_SWIPE = 48,
        EXIT_SWIPE = 76,
        MAX_VERTICAL_DRIFT = 32,
    };
    static bool pressed;
    static bool from_edge, consumed;
    static lv_point_t start;

    lv_point_t point = data->point;

    /* LVGL rotates the raw coordinates after this callback. */
    if (driver->disp->driver->rotated == LV_DISP_ROT_180) {
        point.x = screen_size - 1 - point.x;
        point.y = screen_size - 1 - point.y;
    }

    if (data->state == LV_INDEV_STATE_PRESSED) {
        if (!pressed) {
            start = point;
            int x = point.x - screen_size / 2;
            int y = point.y - screen_size / 2;
            int inner_radius = screen_size / 2 - EDGE_WIDTH;
            from_edge = x < -screen_size / 3 &&
                        x * x + y * y >= inner_radius * inner_radius;
        } else if (abs(point.y - start.y) > MAX_VERTICAL_DRIFT) {
            from_edge = false;
        }
        int distance = point.x - start.x;
        if (from_edge && !consumed && distance > 8)
            lv_indev_wait_release(lv_indev_get_act());
        if (!consumed && from_edge && distance >= BACK_SWIPE && ui_back_on_swipe()) {
            consumed = true;
        } else if (!consumed && from_edge && distance > 0) {
            ui_edge_swipe_progress((unsigned)distance);
        } else if (pressed && !consumed) {
            ui_edge_swipe_progress(0);
        }
        pressed = true;
    } else {
        if (pressed && !consumed) {
            int distance = point.x - start.x;
            bool valid = from_edge && abs(point.y - start.y) <= MAX_VERTICAL_DRIFT;
            if (valid && distance >= BACK_SWIPE)
                lv_indev_wait_release(lv_indev_get_act());
            bool went_back = valid && distance >= BACK_SWIPE && ui_back_on_swipe();
            if (!went_back)
                ui_edge_swipe_release(valid && distance >= EXIT_SWIPE);
        }
        consumed = false;
        pressed = false;
        from_edge = false;
    }
}

/* Pill button for the exit dialog. Takes explicit pressed colors so the
 * slate/pink palette of the stock-style dialog is kept on press. */
static lv_obj_t *exit_button(lv_obj_t *parent, const char *text, lv_coord_t y,
                             uint32_t fg, uint32_t bg, uint32_t bg_pressed,
                             lv_event_cb_t cb)
{
    lv_obj_t *button = lv_btn_create(parent);
    lv_obj_set_size(button, 152, 44);
    lv_obj_set_pos(button, 42, y);
    lv_obj_set_style_radius(button, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(button, lv_color_hex(bg), 0);
    lv_obj_set_style_bg_color(button, lv_color_hex(bg_pressed), LV_STATE_PRESSED);
    lv_obj_set_style_shadow_width(button, 0, 0);
    lv_obj_set_style_pad_all(button, 0, 0);
    lv_obj_t *label = lv_label_create(button);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_font(label, font_body, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(fg), 0);
    lv_obj_center(label);
    lv_obj_add_event_cb(button, cb, LV_EVENT_CLICKED, NULL);
    return button;
}

static void build_exit_dialog(void)
{
    lv_obj_t *layer = lv_layer_top();

    /* Full-screen dark confirmation, like the stock player's exit dialog. */
    exit_shade = lv_obj_create(layer);
    lv_obj_remove_style_all(exit_shade);
    lv_obj_set_size(exit_shade, lv_pct(100), lv_pct(100));
    lv_obj_center(exit_shade);
    lv_obj_clear_flag(exit_shade, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(exit_shade, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(exit_shade, lv_color_hex(COL_EXIT_BG_TOP), 0);
    lv_obj_set_style_bg_grad_color(exit_shade, lv_color_hex(COL_EXIT_BG_B), 0);
    lv_obj_set_style_bg_grad_dir(exit_shade, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_bg_opa(exit_shade, LV_OPA_COVER, 0);

    /* Center the dialog controls on the round display. */
    exit_panel = lv_obj_create(exit_shade);
    lv_obj_remove_style_all(exit_panel);
    lv_obj_clear_flag(exit_panel, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(exit_panel, 236, 208);
    lv_obj_center(exit_panel);
    lv_obj_set_style_bg_opa(exit_panel, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(exit_panel, 0, 0);
    lv_obj_set_style_shadow_width(exit_panel, 0, 0);

    lv_obj_t *question = make_label(exit_panel, "Exit Podcasts?", font_title,
                                     COL_TEXT, 8, 30, 220);
    lv_obj_set_style_text_align(question, LV_TEXT_ALIGN_CENTER, 0);
    exit_button(exit_panel, "Exit", 96, COL_EXIT_PINK, COL_EXIT_SLAB,
                COL_EXIT_SLAB_HI, confirm_exit);
    exit_button(exit_panel, "Cancel", 154, 0xFFFFFF, COL_EXIT_PINK,
                COL_EXIT_PINK_HI, cancel_exit);
    lv_obj_add_flag(exit_shade, LV_OBJ_FLAG_HIDDEN);

    exit_edge = lv_obj_create(layer);
    lv_obj_remove_style_all(exit_edge);
    lv_obj_clear_flag(exit_edge, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(exit_edge, EDGE_DIAMETER, EDGE_DIAMETER);
    lv_obj_align(exit_edge, LV_ALIGN_LEFT_MID, -EDGE_DIAMETER, 0);
    lv_obj_set_style_radius(exit_edge, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(exit_edge, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(exit_edge, 191, 0);

    edge_chevrons = lv_obj_create(exit_edge);
    lv_obj_remove_style_all(edge_chevrons);
    lv_obj_clear_flag(edge_chevrons, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(edge_chevrons, 20, 20);
    lv_obj_set_y(edge_chevrons, (EDGE_DIAMETER - 20) / 2);
    static const lv_point_t chevron[] = {{1, 2}, {7, 10}, {1, 18}};
    for (int i = 0; i < 2; ++i) {
        lv_obj_t *stroke = lv_line_create(edge_chevrons);
        lv_line_set_points(stroke, chevron, 3);
        lv_obj_set_style_line_width(stroke, 2, 0);
        lv_obj_set_style_line_color(stroke, lv_color_hex(0x666666), 0);
        lv_obj_set_style_line_rounded(stroke, true, 0);
        lv_obj_set_x(stroke, i * 8);
    }
    lv_obj_add_flag(exit_edge, LV_OBJ_FLAG_HIDDEN);
}

/* ------------------------------------------------------------------ */
/* Volume popup                                                        */
/* ------------------------------------------------------------------ */

static void update_home_wifi(void)
{
    int color = COL_MUTED;
    if (radio_ui_mode() == 1) {
        if (radio_ui_linked())
            color = COL_OK;
        else if (radio_ui_connecting())
            color = COL_WARN;
    }
    if (color != home_wifi_color) {
        home_wifi_color = color;
        lv_obj_set_style_text_color(home_wifi_icon, lv_color_hex(color), 0);
    }
}

static void build_home_screen(void)
{
    home_screen = new_screen();
    const lv_coord_t action_size = 36;
    lv_obj_t *wifi = make_icon_button(home_screen, LV_SYMBOL_WIFI, 72, 32, action_size,
                                     COL_MUTED, NULL, NULL);
    lv_obj_clear_flag(wifi, LV_OBJ_FLAG_CLICKABLE);
    home_wifi_icon = lv_obj_get_child(wifi, 0);
    lv_obj_set_style_text_font(home_wifi_icon, &lv_font_montserrat_14, 0);
    home_wifi_color = -1;

    make_title(home_screen, APP_NAME);
    make_search_icon(home_screen, 252, 32, action_size, home_search_clicked);

    static const char *tab_text[2] = {"Subscriptions", "Downloads"};
    for (int i = 0; i < 2; ++i) {
        lv_obj_t *tab = lv_btn_create(home_screen);
        lv_obj_set_size(tab, 122, 38);
        lv_obj_set_pos(tab, i == 0 ? 55 : 183, 74);
        lv_obj_set_style_radius(tab, 16, 0);
        lv_obj_set_style_shadow_width(tab, 0, 0);
        lv_obj_set_style_pad_all(tab, 0, 0);
        lv_obj_set_style_bg_color(tab, lv_color_hex(COL_CARD), 0);
        lv_obj_set_style_bg_color(tab, lv_color_hex(COL_CARD_HI), LV_STATE_PRESSED);
        lv_obj_t *label = lv_label_create(tab);
        lv_label_set_text(label, tab_text[i]);
        lv_obj_set_style_text_font(label, font_body, 0);
        lv_obj_set_style_text_color(label, lv_color_hex(COL_MUTED), 0);
        lv_obj_center(label);
        lv_obj_add_event_cb(tab, home_tab_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        home_tab_btn[i] = tab;
    }
    home_list = make_list(home_screen, 45, 122, 270);

    version_label = lv_canvas_create(home_screen);
    draw_version(false);
    lv_obj_align(version_label, LV_ALIGN_CENTER, 170, 0);
    lv_obj_add_flag(version_label, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(version_label, 20);
    lv_obj_add_event_cb(version_label, updates_open, LV_EVENT_CLICKED, NULL);

}

static lv_obj_t *make_search_field(lv_obj_t *parent, const char *placeholder, uint32_t limit)
{
    lv_obj_t *field = lv_textarea_create(parent);
    lv_obj_set_size(field, 220, 42);
    lv_obj_align(field, LV_ALIGN_TOP_MID, 0, 38);
    lv_textarea_set_one_line(field, true);
    lv_textarea_set_max_length(field, limit);
    lv_textarea_set_placeholder_text(field, placeholder);
    lv_obj_set_style_radius(field, 20, 0);
    lv_obj_set_style_bg_color(field, lv_color_hex(COL_CARD), 0);
    lv_obj_set_style_bg_opa(field, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(field, 1, 0);
    lv_obj_set_style_border_color(field, lv_color_hex(COL_STROKE), 0);
    lv_obj_set_style_border_color(field, lv_color_hex(COL_ACCENT), LV_STATE_FOCUSED);
    lv_obj_set_style_pad_hor(field, 16, 0);
    lv_obj_set_style_pad_ver(field, 9, 0);
    lv_obj_set_style_text_font(field, font_body, 0);
    lv_obj_set_style_text_color(field, lv_color_hex(COL_TEXT), 0);
    lv_obj_set_style_text_color(field, lv_color_hex(COL_MUTED), LV_PART_TEXTAREA_PLACEHOLDER);
    lv_obj_set_style_border_color(field, lv_color_white(), LV_PART_CURSOR);
    lv_obj_set_style_border_side(field, LV_BORDER_SIDE_LEFT, LV_PART_CURSOR);
    lv_obj_set_style_border_width(field, 2, LV_PART_CURSOR);
    lv_obj_set_style_bg_opa(field, LV_OPA_TRANSP, LV_PART_CURSOR);
    return field;
}

static void build_podcast_screen(void)
{
    podcast_screen = new_screen();
    podcast_title = make_title(podcast_screen, "");
    lv_obj_set_width(podcast_title, 206);
    lv_obj_align(podcast_title, LV_ALIGN_TOP_MID, -15, 42);
    podcast_author = make_label(podcast_screen, "", font_small, COL_MUTED, 62, 73, 206);
    lv_obj_set_style_text_align(podcast_author, LV_TEXT_ALIGN_CENTER, 0);
    make_search_icon(podcast_screen, 273, 57, 36, podcast_filter_open);

    podcast_list = make_list(podcast_screen, 33, 105, 286);
    podcast_sub_btn = lv_btn_create(podcast_screen);
    lv_obj_remove_style_all(podcast_sub_btn);
    lv_obj_set_size(podcast_sub_btn, 24, 108);
    lv_obj_align(podcast_sub_btn, LV_ALIGN_RIGHT_MID, -1, 0);
    lv_obj_set_ext_click_area(podcast_sub_btn, 16);
    podcast_sub_lbl = lv_canvas_create(podcast_sub_btn);
    lv_obj_clear_flag(podcast_sub_lbl, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(podcast_sub_btn, podcast_subscribe_clicked, LV_EVENT_CLICKED, NULL);

    podcast_filter_overlay = lv_obj_create(podcast_screen);
    lv_obj_remove_style_all(podcast_filter_overlay);
    lv_obj_set_size(podcast_filter_overlay, 360, 360);
    lv_obj_set_style_bg_color(podcast_filter_overlay, lv_color_hex(COL_BG), 0);
    lv_obj_set_style_bg_opa(podcast_filter_overlay, LV_OPA_COVER, 0);
    lv_obj_clear_flag(podcast_filter_overlay, LV_OBJ_FLAG_SCROLLABLE);

    podcast_filter_field = make_search_field(podcast_filter_overlay, "Find episodes", 63);
    lv_obj_add_event_cb(podcast_filter_field, podcast_filter_apply, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(podcast_filter_field, podcast_filter_cancel, LV_EVENT_CANCEL, NULL);
    text_keyboard_create(&podcast_filter_keys, podcast_filter_overlay, podcast_filter_field, font_body, true);
    lv_obj_align(podcast_filter_keys.matrix, LV_ALIGN_TOP_MID, 0, 98);

    lv_obj_t *apply = make_round_button(podcast_filter_overlay, "Search", 0, 0, 154, 42, font_body,
                                        COL_INK, COL_ACCENT, podcast_filter_apply, NULL);
    lv_obj_align(apply, LV_ALIGN_TOP_MID, 0, 273);
    ui_add_back_arrow(podcast_screen);
    lv_obj_add_flag(podcast_filter_overlay, LV_OBJ_FLAG_HIDDEN);
}

static void build_episode_screen(void)
{
    episode_screen = new_screen();
    episode_list = make_list(episode_screen, 43, 30, 274);
    // Initial inset scrolls away with the title on the round display.
    lv_obj_set_style_pad_top(episode_list, 42, 0);
    ui_add_back_arrow(episode_screen);
    lv_obj_set_style_pad_row(episode_list, 12, 0);

    episode_title = make_label(episode_list, "", font_title, COL_TEXT, 0, 0, 0);
    lv_obj_set_width(episode_title, lv_pct(100));
    episode_description = make_label(episode_list, "", font_body, COL_TEXT, 0, 0, 0);
    lv_obj_set_width(episode_description, lv_pct(100));
}

static void build_search_screen(void)
{
    search_screen = new_screen();
    search_field = make_search_field(search_screen, "Title or RSS URL", 255);
    lv_obj_add_event_cb(search_field, search_field_clicked, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(search_field, search_field_ready, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(search_field, search_field_cancel, LV_EVENT_CANCEL, NULL);

    search_results = make_list(search_screen, 32, 83, 296);

    text_keyboard_create(&search_keys, search_screen, search_field, font_body, true);
    lv_obj_align(search_keys.matrix, LV_ALIGN_TOP_MID, 0, 98);
    lv_obj_add_flag(search_keys.matrix, LV_OBJ_FLAG_HIDDEN);

    search_button = make_round_button(search_screen, "Search", 0, 0, 154, 42, font_body, COL_INK,
                                      COL_ACCENT, search_button_clicked, NULL);
    lv_obj_align(search_button, LV_ALIGN_TOP_MID, 0, 273);
    ui_add_back_arrow(search_screen);
    lv_obj_add_flag(search_button, LV_OBJ_FLAG_HIDDEN);
}

/* ------------------------------------------------------------------ */
/* Public API                                                          */
/* ------------------------------------------------------------------ */

void ui_create(void)
{
    backend_init();
    init_fonts();

    build_home_screen();
    build_podcast_screen();
    build_episode_screen();
    build_search_screen();

    status_bar_create();
    build_exit_dialog();

    current = SCR_HOME;
    lv_scr_load(home_screen);
    render_home();
    radio_ui_restore_wifi(home_screen, font_body);
}

void ui_destroy(void)
{
    backend_shutdown();
    for (int i = 0; i < 3; ++i) {
        if (owned_fonts[i]) {
            lv_ft_font_destroy(owned_fonts[i]);
            owned_fonts[i] = NULL;
        }
    }
}

static void refresh_dynamic_rows(void)
{
    static uint32_t last_update;
    if (lv_tick_elaps(last_update) < 150)
        return;
    last_update = lv_tick_get();
    for (int i = 0; current == SCR_PODCAST && i < ep_meta_count; ++i) {
        episode_t *ep = backend_episode_by_id(ep_meta_rows[i].ep_id);
        if (!ep)
            continue;
        char buf[96];
        uint32_t color = COL_MUTED;
        episode_meta(ep, buf, sizeof(buf), &color);
        if (strcmp(lv_label_get_text(ep_meta_rows[i].meta), buf) != 0) {
            lv_label_set_text(ep_meta_rows[i].meta, buf);
            lv_obj_set_style_text_color(ep_meta_rows[i].meta, lv_color_hex(color), 0);
        }
    }
    for (int i = 0; current == SCR_HOME && i < dl_row_count; ++i) {
        episode_t *ep = backend_episode_by_id(dl_rows[i].ep_id);
        if (!ep)
            continue;
        char buf[96];
        uint32_t color = COL_MUTED;
        download_meta(ep, buf, sizeof(buf), &color);
        if (strcmp(lv_label_get_text(dl_rows[i].meta), buf) != 0) {
            lv_label_set_text(dl_rows[i].meta, buf);
            lv_obj_set_style_text_color(dl_rows[i].meta, lv_color_hex(color), 0);
        }
    }
}

void ui_poll(uint32_t dt_ms)
{
    backend_poll(dt_ms);
    update_home_wifi();

    bool need_refresh = false;
    int revision = backend_revision();
    if (revision != last_revision) {
        last_revision = revision;
        const updates_t *u = backend_updates();
        bool available = false;
        for (int i = 0; i < u->count; ++i)
            available |= u->items[i].available;
        draw_version(available && !u->installed);
        need_refresh = true;
    }

    switch (current) {
    case SCR_UPDATES:
        render_updates();
        break;
    case SCR_HOME:
        if (need_refresh) {
            lv_coord_t scroll = lv_obj_get_scroll_y(home_list);
            render_home();
            lv_obj_update_layout(home_list);
            lv_obj_scroll_to_y(home_list, scroll, LV_ANIM_OFF);
        }
        else
            refresh_dynamic_rows();
        break;
    case SCR_PODCAST:
        if (need_refresh) {
            lv_coord_t scroll = lv_obj_get_scroll_y(podcast_list);
            render_podcast();
            lv_obj_update_layout(podcast_list);
            lv_obj_scroll_to_y(podcast_list, scroll, LV_ANIM_OFF);
        }
        else
            refresh_dynamic_rows();
        break;
    case SCR_EPISODE:
        break;
    case SCR_SEARCH:
        if (search_waiting_for_wifi && !radio_ui_connecting()) {
            search_waiting_for_wifi = false;
            backend_request_search(lv_textarea_get_text(search_field));
            need_refresh = true;
        }
        if (need_refresh && lv_obj_has_flag(search_keys.matrix, LV_OBJ_FLAG_HIDDEN))
            render_search_results(lv_textarea_get_text(search_field));
        break;
    }
}
