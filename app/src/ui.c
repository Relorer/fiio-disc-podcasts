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
#include "thumbnail.h"

#include "theme.h"

typedef enum {
    SCR_HOME = 0,
    SCR_PODCAST,
    SCR_SEARCH,
    SCR_EPISODE,
    SCR_UPDATES,
} screen_id;

enum { ROW_POOL = 10 };
typedef enum { SUBSCRIPTIONS, DOWNLOADS, EPISODES, RESULTS } list_kind;

typedef struct {
    lv_obj_t *row, *title, *meta, *button, *avatar;
    int id, state, art_revision;
    char art[ART_BASE_SIZE], fallback[ART_BASE_SIZE];
    bool pending;
} list_row;

typedef struct {
    lv_obj_t *list, *footer;
    list_row slots[ROW_POOL];
    int ids[BACKEND_LIBRARY_LIMIT];
    int count, first, height, revision;
    list_kind kind;
} row_list;

static row_list home_rows[2], feed_rows, result_rows;
static uint32_t last_touch;
static void search_row_clicked(lv_event_t *e);
static void episode_row_clicked(lv_event_t *e);
static void episode_dl_clicked(lv_event_t *e);
static void podcast_row_clicked(lv_event_t *e);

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
static lv_obj_t *home_list[2];
static int home_tab_index;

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
    lv_obj_clear_flag(button, LV_OBJ_FLAG_SCROLL_ON_FOCUS);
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
    // Focus animation on a partially visible row fights the finger drag.
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLL_ON_FOCUS);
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

static void set_text(lv_obj_t *label, const char *text)
{
    if (strcmp(lv_label_get_text(label), text))
        lv_label_set_text(label, text);
}

static void bind_avatar(list_row *slot, const podcast_t *podcast, const episode_t *ep)
{
    char art[ART_BASE_SIZE], fallback[ART_BASE_SIZE];
    backend_artwork_keys(podcast, ep, art, fallback, sizeof(art));
    if (slot->avatar && !strcmp(art, slot->art) && !strcmp(fallback, slot->fallback) &&
        slot->id == (ep ? ep->id : podcast->id))
        return;
    if (!slot->avatar) {
        slot->avatar = lv_obj_create(slot->row);
        lv_obj_remove_style_all(slot->avatar);
        lv_obj_clear_flag(slot->avatar, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_size(slot->avatar, AVATAR_SIZE, AVATAR_SIZE);
        lv_obj_set_pos(slot->avatar, 10, 8);
        lv_obj_set_style_radius(slot->avatar, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(slot->avatar, LV_OPA_COVER, 0);
        lv_obj_set_style_clip_corner(slot->avatar, true, 0);
    }
    strcpy(slot->art, art);
    strcpy(slot->fallback, fallback);
    slot->art_revision = backend_artwork_revision();
    lv_obj_clean(slot->avatar);
    lv_obj_set_style_bg_color(slot->avatar, lv_color_hex(podcast->color), 0);
    char initial[8];
    first_utf8(podcast->title, initial, sizeof(initial));
    lv_obj_center(make_label(slot->avatar, initial, font_title, COL_INK, 0, 0, 0));
    slot->pending = art[0] != 0;
}

static void update_episode(list_row *slot, const episode_t *ep, bool downloads)
{
    char meta[96];
    uint32_t color = COL_MUTED;
    if (downloads)
        download_meta(ep, meta, sizeof(meta), &color);
    else
        episode_meta(ep, meta, sizeof(meta), &color);
    if (strcmp(lv_label_get_text(slot->meta), meta)) {
        lv_label_set_text(slot->meta, meta);
        lv_obj_set_style_text_color(slot->meta, lv_color_hex(color), 0);
    }
    if (slot->state != (int)ep->dl) {
        lv_obj_t *symbol = lv_obj_get_child(slot->button, 0);
        lv_label_set_text(symbol, dl_symbol(ep->dl));
        lv_obj_set_style_text_color(symbol, lv_color_hex(dl_symbol_color(ep->dl)), 0);
        slot->state = ep->dl;
    }
}

static void bind_row(row_list *view, int index)
{
    list_row *slot = &view->slots[index % ROW_POOL];
    int id = view->ids[index];
    bool downloads = view->kind == DOWNLOADS;
    bool episodes = view->kind == EPISODES;
    const episode_t *ep = episodes || downloads ? backend_episode_by_id(id) : NULL;
    const podcast_t *p = backend_podcast_by_id(ep ? ep->podcast_id : id);
    if (!p || ((episodes || downloads) && !ep))
        return;
    if (!slot->row) {
        lv_event_cb_t click = ep ? episode_row_clicked :
                              view->kind == RESULTS ? search_row_clicked : podcast_row_clicked;
        slot->row = make_row(view->list, view->height, click, slot);
        int x = episodes ? 14 : 58;
        int y = episodes ? 8 : downloads ? 5 : 6;
        int width = episodes ? 209 : downloads ? 151 : 197;
        slot->title = make_label(slot->row, "", font_body, COL_TEXT, x, y, width);
        slot->meta = make_label(slot->row, "", font_small, COL_MUTED, x, y + 2 + font_body->line_height, width);
        if (ep) {
            int side = downloads ? 40 : 42;
            slot->button = make_round_button(slot->row, "", downloads ? 219 : 230, downloads ? 7 : 9,
                                             side, side, &lv_font_montserrat_14, COL_TEXT, COL_CARD_HI,
                                             episode_dl_clicked, slot);
            slot->state = -1;
        }
    }
    if (lv_obj_has_flag(slot->row, LV_OBJ_FLAG_HIDDEN))
        lv_obj_clear_flag(slot->row, LV_OBJ_FLAG_HIDDEN);
    int y = index * (view->height + 6);
    if (lv_obj_get_style_y(slot->row, 0) != y)
        lv_obj_set_y(slot->row, y);
    if (!episodes)
        bind_avatar(slot, p, ep);
    slot->id = id;
    set_text(slot->title, ep ? ep->title : p->title);
    if (ep)
        update_episode(slot, ep, downloads);
    else
        set_text(slot->meta, p->author);
}

// Logical positions are stable. Recycling by index modulo the pool size
// leaves all overlapping rows intact when scrolling by one item.
static void sync_window(row_list *view, bool force)
{
    int first = lv_obj_get_scroll_y(view->list) / (view->height + 6) - 2;
    first = LV_MAX(0, LV_MIN(first, view->count - ROW_POOL));
    if (!force && first == view->first)
        return;
    int end = LV_MIN(view->count, first + ROW_POOL);
    for (int i = first; i < end; ++i)
        if (force || i < view->first || i >= view->first + ROW_POOL)
            bind_row(view, i);
    for (int i = end; i < ROW_POOL; ++i) {
        list_row *slot = &view->slots[i];
        if (slot->row) {
            slot->id = 0;
            lv_obj_add_flag(slot->row, LV_OBJ_FLAG_HIDDEN);
        }
    }
    view->first = first;
}

static void list_scrolled(lv_event_t *event)
{
    row_list *view = lv_event_get_user_data(event);
    sync_window(view, false);
}

static void prepare_list(row_list *view, lv_obj_t *list, list_kind kind)
{
    if (!view->list) {
        view->list = list;
        view->kind = kind;
        lv_obj_set_layout(list, 0);
        lv_obj_add_event_cb(list, list_scrolled, LV_EVENT_SCROLL, view);
    }
    view->height = kind == EPISODES ? LV_MAX(62, 16 + font_body->line_height + font_small->line_height)
                                   : LV_MAX(54, 13 + font_body->line_height + font_small->line_height);
    view->count = 0;
}

static void finish_list(row_list *view, const char *hint)
{
    if (!view->footer)
        view->footer = make_hint(view->list, "");
    // A one-pixel end marker preserves scroll extent even for unmounted rows.
    set_text(view->footer, hint ? hint : "");
    lv_obj_set_style_pad_top(view->footer, hint ? 18 : 0, 0);
    lv_obj_set_height(view->footer, hint ? LV_SIZE_CONTENT : 1);
    lv_obj_align(view->footer, LV_ALIGN_TOP_MID, 0, view->count * (view->height + 6));
    sync_window(view, true);
    view->revision = backend_revision();
}

static void poll_rows(row_list *view, bool interacting)
{
    static uint32_t last_progress;
    bool progress_due = lv_tick_elaps(last_progress) >= 150;
    if (progress_due)
        last_progress = lv_tick_get();
    bool can_load = !interacting;
    for (int i = 0; i < ROW_POOL; ++i) {
        list_row *slot = &view->slots[i];
        if (!slot->id)
            continue;
        if (progress_due && slot->state == DL_DOWNLOADING) {
            const episode_t *ep = backend_episode_by_id(slot->id);
            if (ep)
                update_episode(slot, ep, view->kind == DOWNLOADS);
        }
        if (!can_load || !slot->avatar || !slot->art[0])
            continue;
        int revision = backend_artwork_revision();
        if (slot->art_revision != revision) {
            slot->pending = true;
            slot->art_revision = revision;
        }
        if (slot->pending && lv_obj_is_visible(slot->avatar)) {
            slot->pending = !thumbnail_show(slot->avatar, slot->art, slot->fallback, revision);
            can_load = !slot->pending;
        }
    }
}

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
    if (home_rows[home_tab_index].revision != backend_revision())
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
    static lv_obj_t *progress_label;
    if (u->busy && u->status && last_status == u->status && progress_label && u->percent > 0) {
        lv_label_set_text_fmt(progress_label, "%s %d%%", u->status, u->percent);
        last_percent = u->percent;
        return;
    }
    progress_label = NULL;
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
        progress_label = make_hint(updates_list, status);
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
    if (feed_rows.revision != backend_revision() || !feed_rows.count)
        render_podcast();
    current = SCR_PODCAST;
    lv_scr_load(podcast_screen);
}

static void podcast_open(int podcast_id, bool from_search)
{
    if (current_podcast_id != podcast_id || podcast_filter[0])
        feed_rows.revision = -1;
    current_podcast_id = podcast_id;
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
    if (result_rows.revision != backend_revision())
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
    result_rows.revision = -1;
    search_show();
    search_show_keyboard(true);
}

static void home_tab_clicked(lv_event_t *e)
{
    int next = (int)(intptr_t)lv_event_get_user_data(e);
    if (next == home_tab_index)
        return;
    lv_obj_add_flag(home_list[home_tab_index], LV_OBJ_FLAG_HIDDEN);
    home_tab_index = next;
    lv_obj_clear_flag(home_list[home_tab_index], LV_OBJ_FLAG_HIDDEN);
    render_home();
}

static void podcast_row_clicked(lv_event_t *e)
{
    int id = ((list_row *)lv_event_get_user_data(e))->id;
    podcast_open(id, false);
}

static void episode_back_clicked(lv_event_t *e)
{
    (void)e;
    current = episode_return_screen;
    lv_scr_load(current == SCR_PODCAST ? podcast_screen : home_screen);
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
    int id = ((list_row *)lv_event_get_user_data(e))->id;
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
    int id = ((list_row *)lv_event_get_user_data(e))->id;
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
    row_list *view = &home_rows[home_tab_index];
    if (view->list && view->revision == backend_revision())
        return;
    prepare_list(view, home_list[home_tab_index], home_tab_index ? DOWNLOADS : SUBSCRIPTIONS);
    if (home_tab_index) {
        view->count = backend_list_episodes(0, view->ids, BACKEND_LIBRARY_LIMIT);
    } else {
        for (int i = 0; i < backend_podcast_count(); ++i) {
            const podcast_t *p = backend_podcast_at(i);
            if (p && p->subscribed)
                view->ids[view->count++] = p->id;
        }
    }
    const char *hint = NULL;
    if (home_tab_index)
        hint = view->count ? "To listen, open the Podcasts folder in the built-in player." :
                            "No downloads yet.\nOpen a podcast and select an episode.";
    else if (!view->count)
        hint = "No subscriptions yet.\nTap Search to find a podcast.";
    finish_list(view, hint);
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
    set_text(podcast_title, p->title);
    char sub[160];
    snprintf(sub, sizeof(sub), "%s · %d episodes", p->author, backend_episode_count(p->id));
    set_text(podcast_author, sub);

    draw_subscription(p->subscribed);

    row_list *view = &feed_rows;
    prepare_list(view, podcast_list, EPISODES);
    int count = backend_list_episodes(p->id, view->ids, BACKEND_LIBRARY_LIMIT);
    if (!podcast_filter[0]) {
        view->count = count;
    } else {
        for (int i = 0; i < count; ++i) {
            const episode_t *ep = backend_episode_by_id(view->ids[i]);
            if (ep && (episode_contains(ep->title, podcast_filter) ||
                       episode_contains(backend_episode_description(ep), podcast_filter)))
                view->ids[view->count++] = ep->id;
        }
    }
    const char *status = backend_feed_status(p->id);
    finish_list(view, view->count ? NULL : count ? "No matching episodes." :
                status ? status : "No episodes yet.");
}

/* ------------------------------------------------------------------ */
/* Search screen                                                       */
/* ------------------------------------------------------------------ */

static void search_row_clicked(lv_event_t *e)
{
    int id = ((list_row *)lv_event_get_user_data(e))->id;
    podcast_open(id, true);
}

static void render_search_results(const char *query)
{
    row_list *view = &result_rows;
    prepare_list(view, search_results, RESULTS);
    if (search_waiting_for_wifi) {
        finish_list(view, "Connecting to Wi-Fi…");
        return;
    }
    view->count = backend_search(query ? query : "", view->ids, BACKEND_MAX_RESULTS);
    const char *status = backend_search_status();
    finish_list(view, view->count ? NULL : !query || !*query ? "Enter a podcast title or author." :
                status ? status : "No results.");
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

enum { DRAG_THRESHOLD = 7 };

void ui_configure_pointer(lv_disp_t *display, lv_indev_drv_t *driver)
{
    // Match pointer and momentum updates to the LCD refresh interval.
    driver->scroll_limit = DRAG_THRESHOLD;
    lv_timer_set_period(driver->read_timer, 16);
    lv_timer_set_period(display->refr_timer, 16);
}

static lv_obj_t *active_scroll_list(void)
{
    switch (current) {
    case SCR_HOME: return home_list[home_tab_index];
    case SCR_PODCAST: return podcast_list;
    case SCR_SEARCH: return search_results;
    case SCR_EPISODE: return episode_list;
    case SCR_UPDATES: return updates_list;
    }
    return NULL;
}

static bool starts_on_list(lv_point_t point)
{
    if (!lv_obj_has_flag(exit_shade, LV_OBJ_FLAG_HIDDEN))
        return false;
    lv_obj_t *list = active_scroll_list();
    for (lv_obj_t *obj = lv_indev_search_obj(lv_scr_act(), &point); obj; obj = lv_obj_get_parent(obj))
        if (obj == list)
            return true;
    return false;
}

// evdev coalesces events. Smooth the vertical coordinate in fixed point,
// preserving the drag threshold and bounding lag during fast flicks.
static int smooth_drag_y(int previous, int raw, uint32_t elapsed)
{
    int target = raw * 256;
    int dt = (int)LV_CLAMP(1, elapsed, 64);
    int delta = target - previous;
    int lag = delta * 14 / (dt + 14);
    return target - LV_CLAMP(-18 * 256, lag, 18 * 256);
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
    static bool from_edge, consumed, on_list, dragging;
    static int filtered_y;
    static lv_point_t start;

    lv_point_t point = data->point;

    /* LVGL rotates the raw coordinates after this callback. */
    if (driver->disp->driver->rotated == LV_DISP_ROT_180) {
        point.x = screen_size - 1 - point.x;
        point.y = screen_size - 1 - point.y;
    }

    if (data->state == LV_INDEV_STATE_PRESSED) {
        uint32_t elapsed = lv_tick_elaps(last_touch);
        last_touch = lv_tick_get();
        if (!pressed) {
            start = point;
            on_list = starts_on_list(point);
            dragging = false;
            filtered_y = point.y * 256;
            int x = point.x - screen_size / 2;
            int y = point.y - screen_size / 2;
            int inner_radius = screen_size / 2 - EDGE_WIDTH;
            from_edge = x < -screen_size / 3 &&
                        x * x + y * y >= inner_radius * inner_radius;
        } else if (abs(point.y - start.y) > MAX_VERTICAL_DRIFT) {
            from_edge = false;
        }
        int distance = point.x - start.x;
        int dy = point.y - start.y;
        if (on_list && !consumed && (dragging || (abs(dy) >= DRAG_THRESHOLD && abs(dy) > abs(distance)))) {
            from_edge = false;
            filtered_y = smooth_drag_y(filtered_y, point.y, elapsed);
            if (!dragging && abs(filtered_y - start.y * 256) < DRAG_THRESHOLD * 256)
                filtered_y = (start.y + (dy > 0 ? DRAG_THRESHOLD : -DRAG_THRESHOLD)) * 256;
            dragging = true;
            int y = (filtered_y + 128) / 256;
            data->point.y = driver->disp->driver->rotated == LV_DISP_ROT_180 ? screen_size - 1 - y : y;
        }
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
    for (int i = 0; i < 2; ++i)
        home_list[i] = make_list(home_screen, 45, 122, 270);
    lv_obj_add_flag(home_list[1], LV_OBJ_FLAG_HIDDEN);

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

const char *ui_screen_name(void)
{
    switch (current) {
    case SCR_HOME: return home_tab_index ? "downloads" : "subscriptions";
    case SCR_PODCAST: return "podcast";
    case SCR_SEARCH: return "search";
    case SCR_EPISODE: return "episode";
    case SCR_UPDATES: return "updates";
    }
    return "other";
}

void ui_destroy(void)
{
    thumbnail_shutdown();
    backend_shutdown();
    for (int i = 0; i < 3; ++i) {
        if (owned_fonts[i]) {
            lv_ft_font_destroy(owned_fonts[i]);
            owned_fonts[i] = NULL;
        }
    }
}

void ui_poll(uint32_t dt_ms)
{
    lv_obj_t *active_list = active_scroll_list();
    // Bound the delay even if LVGL timers pause while the display is off.
    uint32_t idle = lv_tick_elaps(last_touch);
    bool interacting = idle < 180 || (idle < 1200 && active_list && lv_obj_is_scrolling(active_list));
    wifi_state wifi = WIFI_UNKNOWN;
    if (radio_ui_connecting())
        wifi = WIFI_CONNECTING;
    else if (radio_ui_mode() == 1 && radio_ui_linked())
        wifi = WIFI_LINKED;
    backend_poll(dt_ms, interacting, wifi);
    update_home_wifi();

    int revision = backend_revision();
    if (revision != last_revision) {
        last_revision = revision;
        const updates_t *u = backend_updates();
        bool available = false;
        for (int i = 0; i < u->count; ++i)
            available |= u->items[i].available;
        draw_version(available && !u->installed);
    }

    switch (current) {
    case SCR_UPDATES:
        render_updates();
        break;
    case SCR_HOME:
        if (home_rows[home_tab_index].revision != revision)
            render_home();
        poll_rows(&home_rows[home_tab_index], interacting);
        break;
    case SCR_PODCAST:
        if (feed_rows.revision != revision)
            render_podcast();
        poll_rows(&feed_rows, interacting);
        break;
    case SCR_EPISODE:
        break;
    case SCR_SEARCH:
        if (search_waiting_for_wifi && !radio_ui_connecting()) {
            search_waiting_for_wifi = false;
            backend_request_search(lv_textarea_get_text(search_field));
            result_rows.revision = -1;
        }
        if (lv_obj_has_flag(search_keys.matrix, LV_OBJ_FLAG_HIDDEN)) {
            if (result_rows.revision != backend_revision())
                render_search_results(lv_textarea_get_text(search_field));
            poll_rows(&result_rows, interacting);
        }
        break;
    }
}
