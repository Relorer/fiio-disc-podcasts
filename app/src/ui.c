#include "ui.h"

#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "app.h"
#include "backend.h"
#include "localization.h"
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
    lv_obj_t *row, *title, *meta, *button, *avatar, *badge;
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
static lv_obj_t *create_back_arrow(lv_obj_t *parent, lv_event_cb_t cb);

/* fonts */
static lv_obj_t *exit_shade;
static lv_obj_t *exit_panel;
static lv_obj_t *exit_edge;
static lv_obj_t *edge_chevrons;
static int32_t edge_pull;

enum { EDGE_DIAMETER = 144 };

enum { OWNED_FONT_LIMIT = 24, FONT_PATH_LIMIT = 5 };
static lv_font_t *owned_fonts[OWNED_FONT_LIMIT];
static int owned_font_count;
static const lv_font_t *font_small;
static const lv_font_t *font_body;
static const lv_font_t *font_title;

/* screens */
static screen_id current = SCR_HOME;
static lv_obj_t *home_screen;
static lv_obj_t *podcast_screen;
static lv_obj_t *search_screen;

/* home */
static lv_obj_t *home_title;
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
static lv_obj_t *exit_question_label, *exit_yes_label, *exit_no_label;
static lv_obj_t *podcast_filter_apply_button, *search_button;
static screen_id episode_return_screen;

/* search */
static lv_obj_t *search_field;
static lv_obj_t *search_results;
static text_keyboard search_keys;
static bool search_waiting_for_wifi;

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
        snprintf(out, out_size, "%s", T(TODAY));
    else if (days == 1)
        snprintf(out, out_size, "%s", T(YESTERDAY));
    else
        snprintf(out, out_size, T(DAYS_AGO), days);
}

static lv_font_t *load_ft(const char *path, uint16_t px)
{
    lv_ft_info_t info = {.name = path, .weight = px};
    if (!lv_ft_font_init(&info))
        return NULL;
    return info.font;
}

static bool same_path_fold(const char *a, const char *b)
{
    while (*a && *b) {
        unsigned char ca = (unsigned char)*a++;
        unsigned char cb = (unsigned char)*b++;
        if (ca >= 'A' && ca <= 'Z')
            ca = (unsigned char)(ca + ('a' - 'A'));
        if (cb >= 'A' && cb <= 'Z')
            cb = (unsigned char)(cb + ('a' - 'A'));
        if (ca == '\\')
            ca = '/';
        if (cb == '\\')
            cb = '/';
        if (ca != cb)
            return false;
    }
    return *a == 0 && *b == 0;
}

static void add_font_path(char paths[FONT_PATH_LIMIT][512], int *count, const char *path)
{
    if (!path || !*path || *count >= FONT_PATH_LIMIT || access(path, R_OK) != 0)
        return;
    for (int i = 0; i < *count; ++i)
        if (same_path_fold(paths[i], path))
            return;
    snprintf(paths[*count], 512, "%s", path);
    ++*count;
}

#ifdef _WIN32
static int cjk_font_order(language_t language, int order[4])
{
    static const int zh_cn[4] = {0, 1, 2, 3};
    static const int zh_tw[4] = {1, 0, 2, 3};
    static const int ja[4] = {2, 0, 1, 3};
    static const int ko[4] = {3, 0, 1, 2};
    const int *source = zh_cn;
    if (language == LANG_ZH_TW)
        source = zh_tw;
    else if (language == LANG_JA)
        source = ja;
    else if (language == LANG_KO)
        source = ko;
    for (int i = 0; i < 4; ++i)
        order[i] = source[i];
    return 4;
}
#endif

static void init_fonts(void)
{
    char paths[FONT_PATH_LIMIT][512];
    int path_count = 0;
    const language_t language = localization_language();
#ifdef _WIN32
    const char *primary = getenv("PODCASTS_PREVIEW_FONT");
    if (primary && access(primary, R_OK) == 0)
        add_font_path(paths, &path_count, primary);
    const char *windir = getenv("WINDIR");
    if (windir && *windir) {
        char candidate[512];
        if (!path_count) {
            const char *name = "segoeui.ttf";
            if (language == LANG_ZH_CN)
                name = "msyh.ttc";
            else if (language == LANG_ZH_TW)
                name = "msjh.ttc";
            else if (language == LANG_JA)
                name = "YuGothR.ttc";
            else if (language == LANG_KO)
                name = "malgun.ttf";
            snprintf(candidate, sizeof(candidate), "%s/Fonts/%s", windir, name);
            add_font_path(paths, &path_count, candidate);
        }
        static const char *const cjk_names[4] = {
            "msyh.ttc", "msjh.ttc", "YuGothR.ttc", "malgun.ttf"
        };
        int order[4];
        cjk_font_order(language, order);
        for (int i = 0; i < 4; ++i) {
            snprintf(candidate, sizeof(candidate), "%s/Fonts/%s", windir, cjk_names[order[i]]);
            add_font_path(paths, &path_count, candidate);
        }
        if (path_count < FONT_PATH_LIMIT) {
            snprintf(candidate, sizeof(candidate), "%s/Fonts/segoeui.ttf", windir);
            add_font_path(paths, &path_count, candidate);
        }
    }
#else
    (void)language;
    add_font_path(paths, &path_count, "/usr/project/config/fonts/SourceHanSans-Regular.ttc");
#endif
    static const uint16_t sizes[3] = {14, 17, 20};
    lv_font_t *heads[3] = {NULL, NULL, NULL};
    for (int s = 0; s < 3; ++s) {
        lv_font_t *previous = NULL;
        for (int i = 0; i < path_count; ++i) {
            lv_font_t *font = load_ft(paths[i], sizes[s]);
            if (!font)
                continue;
            if (owned_font_count < OWNED_FONT_LIMIT)
                owned_fonts[owned_font_count++] = font;
            if (previous)
                previous->fallback = font;
            else
                heads[s] = font;
            previous = font;
        }
        if (previous)
            previous->fallback = &lv_font_montserrat_20;
    }
    font_small = heads[0] ? heads[0] : &lv_font_montserrat_14;
    font_body = heads[1] ? heads[1] : &lv_font_montserrat_14;
    font_title = heads[2] ? heads[2] : &lv_font_montserrat_20;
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
    lv_obj_set_size(label, 160, font_title->line_height);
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
        snprintf(out, out_size, T(QUEUED_DURATION), dur);
        *color = COL_MUTED;
        break;
    case DL_DOWNLOADING:
        snprintf(out, out_size, T(DOWNLOADING_PERCENT), ep->progress);
        *color = COL_ACCENT;
        break;
    case DL_ERROR:
        snprintf(out, out_size, T(DOWNLOAD_FAILED_DURATION), dur);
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
        snprintf(out, out_size, "%s", T(QUEUED));
        *color = COL_MUTED;
        break;
    case DL_DOWNLOADING:
        snprintf(out, out_size, T(DOWNLOADING_PERCENT), ep->progress);
        *color = COL_ACCENT;
        break;
    case DL_DONE:
        snprintf(out, out_size, backend_episode_has_transcript(ep) ? T(TRANSCRIPT_ON_CARD) : T(DOWNLOADED_DURATION), dur);
        *color = COL_OK;
        break;
    case DL_ERROR:
        snprintf(out, out_size, "%s", T(FAILED_TAP_RETRY));
        *color = COL_ERR;
        break;
    default:
        snprintf(out, out_size, "%s", T(NOT_DOWNLOADED));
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
    if (view->kind == SUBSCRIPTIONS) {
        if (!slot->badge) {
            slot->badge = lv_obj_create(slot->row);
            lv_obj_remove_style_all(slot->badge);
            lv_obj_clear_flag(slot->badge, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
            lv_obj_set_size(slot->badge, 11, 11);
            lv_obj_set_pos(slot->badge, 39, 6);
            lv_obj_set_style_radius(slot->badge, LV_RADIUS_CIRCLE, 0);
            lv_obj_set_style_bg_color(slot->badge, lv_color_hex(COL_ACCENT), 0);
            lv_obj_set_style_bg_opa(slot->badge, LV_OPA_COVER, 0);
            lv_obj_set_style_border_width(slot->badge, 2, 0);
            lv_obj_set_style_border_color(slot->badge, lv_color_hex(COL_CARD), 0);
        }
        if (backend_podcast_has_new_episodes(p->id))
            lv_obj_clear_flag(slot->badge, LV_OBJ_FLAG_HIDDEN);
        else
            lv_obj_add_flag(slot->badge, LV_OBJ_FLAG_HIDDEN);
    }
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

static lv_obj_t *updates_screen, *updates_list, *version_label, *updates_title;
static int release_index = -1;
static bool redraw_updates;
static int last_percent;
static const char *last_status;
static void refresh_language_ui(void);
static void refresh_layout_ui(void);
static void drawer_refresh_language(void);
static void set_tab_label(lv_obj_t *label, const char *text);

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
        updates_title = make_title(updates_screen, T(UPDATES));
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
    const char *localized_status = u->status ? localization_status(u->status) : NULL;
    if (!redraw_updates && last_percent == u->percent && last_status == u->status)
        return;
    redraw_updates = false;
    static lv_obj_t *progress_label;
    if (u->busy && localized_status && last_status == u->status && progress_label && u->percent > 0) {
        lv_label_set_text_fmt(progress_label, "%s %d%%", localized_status, u->percent);
        last_percent = u->percent;
        return;
    }
    progress_label = NULL;
    last_percent = u->percent;
    last_status = u->status;
    lv_obj_clean(updates_list);
    lv_obj_scroll_to_y(updates_list, 0, LV_ANIM_OFF);
    char version_text[64];
    snprintf(version_text, sizeof(version_text), T(CURRENT_VERSION), APP_VERSION);
    make_hint(updates_list, version_text);
    if (localized_status) {
        char status[160];
        if (u->busy && u->percent > 0)
            snprintf(status, sizeof(status), "%s %d%%", localized_status, u->percent);
        else
            snprintf(status, sizeof(status), "%s", localized_status);
        progress_label = make_hint(updates_list, status);
        if (u->busy || u->installed)
            return;
    }
    if (release_index >= 0 && release_index < u->count) {
        const release_t *r = &u->items[release_index];
        char title[96];
        if (r->available)
            snprintf(title, sizeof(title), T(INSTALL_VERSION), r->tag);
        else
            snprintf(title, sizeof(title), "%s", r->tag);
        lv_obj_t *row = make_row(updates_list, 48, r->available ? install_clicked : NULL, NULL);
        lv_obj_center(make_label(row, title, font_body, r->available ? COL_ACCENT : COL_TEXT, 0, 0, 0));
        make_hint(updates_list, r->notes[0] ? r->notes : T(NO_RELEASE_NOTES));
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

static void refresh_language_ui(void)
{
    if (home_title)
        lv_label_set_text(home_title, T(APP_NAME));
    if (home_tab_btn[0])
        set_tab_label(lv_obj_get_child(home_tab_btn[0], 0), T(TAB_SUBSCRIPTIONS));
    if (home_tab_btn[1])
        set_tab_label(lv_obj_get_child(home_tab_btn[1], 0), T(TAB_DOWNLOADS));
    if (search_field)
        lv_textarea_set_placeholder_text(search_field, T(SEARCH_PLACEHOLDER));
    if (podcast_filter_field)
        lv_textarea_set_placeholder_text(podcast_filter_field, T(FIND_EPISODES));
    if (podcast_filter_apply_button)
        lv_label_set_text(lv_obj_get_child(podcast_filter_apply_button, 0), T(SEARCH));
    if (search_button)
        lv_label_set_text(lv_obj_get_child(search_button, 0), T(SEARCH));
    if (updates_title)
        lv_label_set_text(updates_title, T(UPDATES));
    if (exit_question_label)
        lv_label_set_text(exit_question_label, T(EXIT_PODCASTS));
    if (exit_yes_label)
        lv_label_set_text(exit_yes_label, T(EXIT));
    if (exit_no_label)
        lv_label_set_text(exit_no_label, T(CANCEL));
    text_keyboard_refresh(&search_keys);
    text_keyboard_refresh(&podcast_filter_keys);
    radio_ui_refresh_language();
    for (int i = 0; i < 2; ++i)
        home_rows[i].revision = -1;
    feed_rows.revision = -1;
    result_rows.revision = -1;
    redraw_updates = true;
    drawer_refresh_language();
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
    backend_podcast_opened(podcast_id);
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
        lv_label_set_text(episode_description, *description ? description : T(NO_DESCRIPTION));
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
        hint = view->count ? T(DOWNLOADS_HINT) : T(NO_DOWNLOADS);
    else if (!view->count)
        hint = T(NO_SUBSCRIPTIONS);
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
                          const char *text, uint32_t fg, uint32_t bg, const lv_font_t *font)
{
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
                      highlight ? COL_ACCENT : COL_EDGE, COL_BG, &lv_font_montserrat_14);
        previous = highlight;
    }
}

static void draw_subscription(bool subscribed)
{
    enum { width = 96, height = 18 };
    static lv_color_t rotated[width * height];
    static int previous = -1;
    static language_t previous_language = LANG_COUNT;
    language_t language = localization_language();
    if (previous == subscribed && previous_language == language &&
        lv_canvas_get_img(podcast_sub_lbl)->data == (uint8_t *)rotated)
        return;
    draw_vertical(podcast_sub_lbl, rotated, width, height,
                  subscribed ? T(SUBSCRIBED) : T(SUBSCRIBE),
                  subscribed ? COL_EDGE : COL_ACCENT, COL_BG, font_small);
    lv_obj_center(podcast_sub_lbl);
    previous = subscribed;
    previous_language = language;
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
    text_keyboard_refresh(&podcast_filter_keys);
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
    char sub[192];
    snprintf(sub, sizeof(sub), T(PODCAST_AUTHOR_EPISODES), p->author, backend_episode_count(p->id));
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
    if (status)
        status = localization_status(status);
    finish_list(view, view->count ? NULL : count ? T(NO_MATCHING_EPISODES) :
                status ? status : T(NO_EPISODES));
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
        finish_list(view, T(CONNECTING_WIFI));
        return;
    }
    view->count = backend_search(query ? query : "", view->ids, BACKEND_MAX_RESULTS);
    const char *status = backend_search_status();
    if (status)
        status = localization_status(status);
    finish_list(view, view->count ? NULL : !query || !*query ? T(SEARCH_PLACEHOLDER) :
                status ? status : T(NO_RESULTS));
}

static void search_show_keyboard(bool show)
{
    if (show) {
        text_keyboard_refresh(&search_keys);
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
/* Settings drawer                                                     */
/* ------------------------------------------------------------------ */

enum { DRAWER_HEIGHT = 360, DRAWER_COLUMNS = 2 };
enum { DRAWER_VIEW_MAIN = 0, DRAWER_VIEW_LANGUAGE, DRAWER_VIEW_LAYOUTS };

static lv_obj_t *drawer_shade, *drawer_panel, *drawer_title, *drawer_back_btn;
static lv_obj_t *drawer_main, *drawer_language_view, *drawer_layouts_view;
static lv_obj_t *drawer_language_label, *drawer_layouts_label;
static lv_obj_t *drawer_language_btn[LANG_COUNT];
static lv_obj_t *drawer_layout_btn[LANG_COUNT];
static bool drawer_built;
static bool drawer_shown;
static int drawer_view = DRAWER_VIEW_MAIN;
static int drawer_offset;

static void drawer_refresh_language(void);
static void refresh_layout_ui(void);

static void fit_label_font(lv_obj_t *label, const char *text, const lv_font_t *preferred,
                           const lv_font_t *fallback, lv_coord_t width)
{
    lv_label_set_text(label, text);
    const lv_font_t *font = preferred;
    if (font && fallback && lv_txt_get_width(text, (uint32_t)strlen(text), font, 0,
                                             LV_TEXT_FLAG_NONE) > width)
        font = fallback;
    if (font && font_small && font != font_small &&
        lv_txt_get_width(text, (uint32_t)strlen(text), font, 0, LV_TEXT_FLAG_NONE) > width)
        font = font_small;
    if (font)
        lv_obj_set_style_text_font(label, font, 0);
}

static lv_obj_t *drawer_row(lv_obj_t *parent, lv_coord_t y, lv_event_cb_t cb)
{
    lv_obj_t *row = lv_btn_create(parent);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLL_ON_FOCUS);
    lv_obj_set_size(row, 264, 48);
    lv_obj_set_pos(row, 48, y);
    lv_obj_set_style_radius(row, 16, 0);
    lv_obj_set_style_shadow_width(row, 0, 0);
    lv_obj_set_style_pad_all(row, 0, 0);
    lv_obj_set_style_bg_color(row, lv_color_hex(COL_BG), 0);
    lv_obj_set_style_bg_color(row, lv_color_hex(COL_CARD_HI), LV_STATE_PRESSED);
    lv_obj_add_event_cb(row, cb, LV_EVENT_CLICKED, NULL);
    return row;
}

static lv_obj_t *drawer_row_label(lv_obj_t *row)
{
    lv_obj_t *label = lv_label_create(row);
    lv_obj_set_width(label, 244);
    lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(label, font_body, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(COL_TEXT), 0);
    lv_obj_center(label);
    return label;
}

static lv_obj_t *drawer_choice_button(lv_obj_t *parent, int col, int row, const char *text,
                                      lv_event_cb_t cb, int data)
{
    lv_obj_t *button = lv_btn_create(parent);
    lv_obj_clear_flag(button, LV_OBJ_FLAG_SCROLL_ON_FOCUS);
    lv_obj_set_size(button, 126, 33);
    lv_obj_set_pos(button, col ? 186 : 48, 106 + row * 37);
    lv_obj_set_style_radius(button, 14, 0);
    lv_obj_set_style_shadow_width(button, 0, 0);
    lv_obj_set_style_pad_all(button, 0, 0);
    lv_obj_set_style_bg_color(button, lv_color_hex(COL_BG), 0);
    lv_obj_set_style_bg_color(button, lv_color_hex(COL_CARD_HI), LV_STATE_PRESSED);
    lv_obj_t *label = lv_label_create(button);
    lv_obj_set_width(label, 116);
    lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(COL_TEXT), 0);
    fit_label_font(label, text, font_body, font_small, 114);
    lv_obj_center(label);
    lv_obj_add_event_cb(button, cb, LV_EVENT_CLICKED, (void *)(intptr_t)data);
    return button;
}

static void style_choice_button(lv_obj_t *button, bool selected)
{
    if (!button)
        return;
    lv_obj_set_style_bg_color(button, lv_color_hex(selected ? COL_ACCENT : COL_BG), 0);
    lv_obj_set_style_bg_color(button, lv_color_hex(selected ? COL_ACCENT_HI : COL_CARD_HI),
                              LV_STATE_PRESSED);
    lv_obj_t *label = lv_obj_get_child(button, 0);
    if (label)
        lv_obj_set_style_text_color(label, lv_color_hex(selected ? COL_INK : COL_TEXT), 0);
}

static void update_drawer_language_buttons(void)
{
    language_t active = localization_language();
    for (int i = 0; i < LANG_COUNT; ++i)
        style_choice_button(drawer_language_btn[i], i == (int)active);
}

static void update_drawer_layout_buttons(void)
{
    for (int i = 0; i < LANG_COUNT; ++i)
        style_choice_button(drawer_layout_btn[i], text_keyboard_layout_selected((language_t)i));
}

static void drawer_update_title(void)
{
    if (!drawer_title)
        return;
    const char *text = T(SETTINGS);
    if (drawer_view == DRAWER_VIEW_LANGUAGE)
        text = T(LANGUAGE);
    else if (drawer_view == DRAWER_VIEW_LAYOUTS)
        text = T(KEYBOARD_LAYOUTS);
    fit_label_font(drawer_title, text, font_title, font_body, 236);
}

static void drawer_refresh_language(void)
{
    if (!drawer_built)
        return;
    drawer_update_title();
    if (drawer_language_label) {
        char language_text[128];
        snprintf(language_text, sizeof(language_text), T(LANGUAGE_CURRENT),
                 localization_native_name(localization_language()));
        fit_label_font(drawer_language_label, language_text, font_body, font_small, 244);
    }
    if (drawer_layouts_label)
        fit_label_font(drawer_layouts_label, T(KEYBOARD_LAYOUTS), font_body, font_small, 244);
    update_drawer_language_buttons();
    update_drawer_layout_buttons();
}

static void refresh_layout_ui(void)
{
    if (drawer_built)
        update_drawer_layout_buttons();
    text_keyboard_refresh(&search_keys);
    text_keyboard_refresh(&podcast_filter_keys);
    radio_ui_refresh_language();
}

static void drawer_language_clicked(lv_event_t *e)
{
    language_t language = (language_t)(intptr_t)lv_event_get_user_data(e);
    if (language == localization_language())
        return;
    localization_set_language(language, true);
    text_keyboard_set_language(language);
    refresh_language_ui();
}

static void drawer_layout_clicked(lv_event_t *e)
{
    language_t layout = (language_t)(intptr_t)lv_event_get_user_data(e);
    if (text_keyboard_toggle_layout(layout))
        refresh_layout_ui();
}

static void drawer_set_offset_value(int offset)
{
    if (offset < 0)
        offset = 0;
    if (offset > DRAWER_HEIGHT)
        offset = DRAWER_HEIGHT;
    drawer_offset = offset;
    lv_obj_set_y(drawer_panel, offset - DRAWER_HEIGHT);
    lv_obj_set_style_bg_opa(drawer_shade, (lv_opa_t)(offset * 150 / DRAWER_HEIGHT), 0);
}

static void drawer_anim_exec(void *object, int32_t value)
{
    (void)object;
    drawer_set_offset_value((int)value);
}

static void drawer_anim_ready(lv_anim_t *animation)
{
    (void)animation;
    if (!drawer_shown) {
        lv_obj_add_flag(drawer_shade, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(drawer_panel, LV_OBJ_FLAG_HIDDEN);
    }
}

static void drawer_animate(bool open, bool instant)
{
    if (!drawer_built)
        return;
    if (instant) {
        lv_anim_del(drawer_panel, drawer_anim_exec);
        drawer_shown = open;
        if (open) {
            lv_obj_clear_flag(drawer_shade, LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(drawer_panel, LV_OBJ_FLAG_HIDDEN);
            drawer_set_offset_value(DRAWER_HEIGHT);
        } else {
            drawer_set_offset_value(0);
            lv_obj_add_flag(drawer_shade, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(drawer_panel, LV_OBJ_FLAG_HIDDEN);
        }
        return;
    }
    int target = open ? DRAWER_HEIGHT : 0;
    lv_anim_del(drawer_panel, drawer_anim_exec);
    lv_obj_clear_flag(drawer_shade, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(drawer_panel, LV_OBJ_FLAG_HIDDEN);
    drawer_shown = open;
    if (drawer_offset == target) {
        drawer_set_offset_value(target);
        if (!open) {
            lv_obj_add_flag(drawer_shade, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(drawer_panel, LV_OBJ_FLAG_HIDDEN);
        }
        return;
    }
    lv_anim_t animation;
    lv_anim_init(&animation);
    lv_anim_set_var(&animation, drawer_panel);
    lv_anim_set_exec_cb(&animation, drawer_anim_exec);
    lv_anim_set_values(&animation, drawer_offset, target);
    lv_anim_set_time(&animation, 220);
    lv_anim_set_path_cb(&animation, lv_anim_path_ease_out);
    lv_anim_set_ready_cb(&animation, drawer_anim_ready);
    lv_anim_start(&animation);
}

static void drawer_begin_pull(void)
{
    if (!drawer_built)
        return;
    lv_anim_del(drawer_panel, drawer_anim_exec);
    lv_obj_clear_flag(drawer_shade, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(drawer_panel, LV_OBJ_FLAG_HIDDEN);
    drawer_set_offset_value(0);
    drawer_shown = true;
    drawer_view = DRAWER_VIEW_MAIN;
    lv_obj_add_flag(drawer_language_view, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(drawer_layouts_view, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(drawer_main, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(drawer_back_btn, LV_OBJ_FLAG_HIDDEN);
    drawer_refresh_language();
}

static void drawer_finish_drag(bool open)
{
    drawer_animate(open, false);
}

static void drawer_set_view(int view)
{
    drawer_view = view;
    if (!drawer_built)
        return;
    if (view == DRAWER_VIEW_MAIN)
        lv_obj_clear_flag(drawer_main, LV_OBJ_FLAG_HIDDEN);
    else
        lv_obj_add_flag(drawer_main, LV_OBJ_FLAG_HIDDEN);
    if (view == DRAWER_VIEW_LANGUAGE)
        lv_obj_clear_flag(drawer_language_view, LV_OBJ_FLAG_HIDDEN);
    else
        lv_obj_add_flag(drawer_language_view, LV_OBJ_FLAG_HIDDEN);
    if (view == DRAWER_VIEW_LAYOUTS)
        lv_obj_clear_flag(drawer_layouts_view, LV_OBJ_FLAG_HIDDEN);
    else
        lv_obj_add_flag(drawer_layouts_view, LV_OBJ_FLAG_HIDDEN);
    if (view == DRAWER_VIEW_MAIN)
        lv_obj_add_flag(drawer_back_btn, LV_OBJ_FLAG_HIDDEN);
    else
        lv_obj_clear_flag(drawer_back_btn, LV_OBJ_FLAG_HIDDEN);
    drawer_update_title();
}

static void drawer_shade_clicked(lv_event_t *e)
{
    (void)e;
    drawer_animate(false, false);
}

static void drawer_handle_clicked(lv_event_t *e)
{
    (void)e;
    drawer_animate(false, false);
}

static void drawer_back_clicked(lv_event_t *e)
{
    (void)e;
    drawer_set_view(DRAWER_VIEW_MAIN);
}

static void drawer_language_row_clicked(lv_event_t *e)
{
    (void)e;
    drawer_refresh_language();
    drawer_set_view(DRAWER_VIEW_LANGUAGE);
}

static void drawer_layouts_row_clicked(lv_event_t *e)
{
    (void)e;
    drawer_refresh_language();
    drawer_set_view(DRAWER_VIEW_LAYOUTS);
}

static bool drawer_back_action(void)
{
    if (!drawer_shown)
        return false;
    if (drawer_view != DRAWER_VIEW_MAIN) {
        drawer_set_view(DRAWER_VIEW_MAIN);
        return true;
    }
    drawer_animate(false, false);
    return true;
}

static lv_obj_t *drawer_view_container(lv_obj_t *parent)
{
    lv_obj_t *view = lv_obj_create(parent);
    lv_obj_remove_style_all(view);
    lv_obj_set_size(view, 360, DRAWER_HEIGHT);
    lv_obj_set_pos(view, 0, 0);
    lv_obj_clear_flag(view, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(view, LV_OBJ_FLAG_CLICKABLE);
    return view;
}

static void drawer_build(void)
{
    lv_obj_t *layer = lv_layer_top();

    drawer_shade = lv_obj_create(layer);
    lv_obj_remove_style_all(drawer_shade);
    lv_obj_set_size(drawer_shade, 360, 360);
    lv_obj_set_pos(drawer_shade, 0, 0);
    lv_obj_set_style_bg_color(drawer_shade, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(drawer_shade, LV_OPA_TRANSP, 0);
    lv_obj_clear_flag(drawer_shade, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(drawer_shade, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(drawer_shade, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(drawer_shade, drawer_shade_clicked, LV_EVENT_CLICKED, NULL);

    drawer_panel = lv_obj_create(layer);
    lv_obj_remove_style_all(drawer_panel);
    lv_obj_set_size(drawer_panel, 360, DRAWER_HEIGHT);
    lv_obj_set_pos(drawer_panel, 0, -DRAWER_HEIGHT);
    lv_obj_set_style_bg_color(drawer_panel, lv_color_hex(COL_CARD), 0);
    lv_obj_set_style_bg_opa(drawer_panel, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(drawer_panel, 44, 0);
    lv_obj_clear_flag(drawer_panel, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(drawer_panel, LV_OBJ_FLAG_HIDDEN);

    drawer_main = drawer_view_container(drawer_panel);
    lv_obj_t *language_row = drawer_row(drawer_main, 108, drawer_language_row_clicked);
    drawer_language_label = drawer_row_label(language_row);
    lv_obj_t *layouts_row = drawer_row(drawer_main, 166, drawer_layouts_row_clicked);
    drawer_layouts_label = drawer_row_label(layouts_row);

    drawer_language_view = drawer_view_container(drawer_panel);
    drawer_layouts_view = drawer_view_container(drawer_panel);
    for (int i = 0; i < LANG_COUNT; ++i) {
        int col = i % DRAWER_COLUMNS;
        int row = i / DRAWER_COLUMNS;
        drawer_language_btn[i] = drawer_choice_button(
            drawer_language_view, col, row, localization_native_name((language_t)i),
            drawer_language_clicked, i);
        drawer_layout_btn[i] = drawer_choice_button(
            drawer_layouts_view, col, row, localization_native_name((language_t)i),
            drawer_layout_clicked, i);
    }
    lv_obj_add_flag(drawer_language_view, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(drawer_layouts_view, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *handle = lv_btn_create(drawer_panel);
    lv_obj_set_size(handle, 84, 28);
    lv_obj_align(handle, LV_ALIGN_TOP_MID, 0, 4);
    lv_obj_set_style_bg_opa(handle, LV_OPA_TRANSP, 0);
    lv_obj_set_style_shadow_width(handle, 0, 0);
    lv_obj_set_style_pad_all(handle, 0, 0);
    lv_obj_add_event_cb(handle, drawer_handle_clicked, LV_EVENT_CLICKED, NULL);
    lv_obj_t *grip = lv_obj_create(handle);
    lv_obj_remove_style_all(grip);
    lv_obj_clear_flag(grip, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(grip, 36, 4);
    lv_obj_set_style_radius(grip, 2, 0);
    lv_obj_set_style_bg_color(grip, lv_color_hex(COL_EDGE), 0);
    lv_obj_set_style_bg_opa(grip, LV_OPA_COVER, 0);
    lv_obj_center(grip);

    drawer_title = lv_label_create(drawer_panel);
    lv_obj_set_width(drawer_title, 236);
    lv_label_set_long_mode(drawer_title, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(drawer_title, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(drawer_title, lv_color_hex(COL_TEXT), 0);
    lv_obj_align(drawer_title, LV_ALIGN_TOP_MID, 0, 34);

    drawer_back_btn = create_back_arrow(drawer_panel, drawer_back_clicked);
    lv_obj_add_flag(drawer_back_btn, LV_OBJ_FLAG_HIDDEN);

    drawer_built = true;
    drawer_shown = false;
    drawer_view = DRAWER_VIEW_MAIN;
    drawer_set_view(DRAWER_VIEW_MAIN);
    drawer_refresh_language();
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
    if (drawer_shown || lv_scr_act() != home_screen || (!distance && !edge_pull))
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
    if (drawer_back_action())
        return;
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
    if (!drawer_shown && lv_scr_act() == home_screen)
        return false;
    navigate_back(NULL);
    return true;
}

static lv_obj_t *create_back_arrow(lv_obj_t *parent, lv_event_cb_t cb)
{
    static const lv_point_t arrow[] = {
        {3, 0}, {0, 17}, {3, 34}
    };
    lv_obj_t *hit = lv_obj_create(parent);
    lv_obj_remove_style_all(hit);
    lv_obj_set_size(hit, 25, 82);
    lv_obj_align(hit, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_clear_flag(hit, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(hit, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *line = lv_line_create(hit);
    lv_line_set_points(line, arrow, sizeof(arrow) / sizeof(arrow[0]));
    lv_obj_set_pos(line, 7, 24);
    lv_obj_set_style_line_width(line, 2, 0);
    lv_obj_set_style_line_rounded(line, true, 0);
    lv_obj_set_style_line_color(line, lv_color_hex(COL_EDGE), 0);
    lv_obj_clear_flag(line, LV_OBJ_FLAG_CLICKABLE);
    return hit;
}

void ui_add_back_arrow(lv_obj_t *screen)
{
    create_back_arrow(screen, navigate_back);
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
    if (drawer_shown || !lv_obj_has_flag(exit_shade, LV_OBJ_FLAG_HIDDEN))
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

static bool drawer_drag_should_open(bool opening, int dy, uint32_t elapsed)
{
    int moved = opening ? dy : -dy;
    if (elapsed < 1)
        elapsed = 1;
    bool flick = moved >= 32 && (long)moved * 1000 / (long)elapsed >= 600;
    if (opening)
        return drawer_offset * 2 >= DRAWER_HEIGHT || flick;
    return drawer_offset * 2 >= DRAWER_HEIGHT && !flick;
}

void ui_handle_touch(lv_indev_drv_t *driver, lv_indev_data_t *data)
{
    enum {
        screen_size = 360,
        EDGE_WIDTH = 25,
        BACK_SWIPE = 48,
        EXIT_SWIPE = 76,
        TOP_ZONE = 46,
        MAX_VERTICAL_DRIFT = 32,
        DRAWER_DRAG_NONE = 0,
        DRAWER_DRAG_OPEN,
        DRAWER_DRAG_CLOSE,
    };
    static bool pressed;
    static bool from_edge, from_top, consumed, on_list, dragging;
    static int filtered_y;
    static lv_point_t start;
    static int drawer_drag, drawer_drag_origin;
    static uint32_t press_tick;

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
            press_tick = last_touch;
            on_list = starts_on_list(point);
            dragging = false;
            drawer_drag = DRAWER_DRAG_NONE;
            drawer_drag_origin = 0;
            filtered_y = point.y * 256;
            int x = point.x - screen_size / 2;
            int y = point.y - screen_size / 2;
            int inner_radius = screen_size / 2 - EDGE_WIDTH;
            from_edge = x < -screen_size / 3 &&
                        x * x + y * y >= inner_radius * inner_radius;
            from_top = !drawer_shown && lv_obj_has_flag(exit_shade, LV_OBJ_FLAG_HIDDEN) &&
                       point.y <= TOP_ZONE && abs(point.x - screen_size / 2) <= 125;
        } else if (abs(point.y - start.y) > MAX_VERTICAL_DRIFT) {
            from_edge = false;
        }
        int distance = point.x - start.x;
        int dy = point.y - start.y;
        if (drawer_drag == DRAWER_DRAG_OPEN) {
            drawer_set_offset_value(dy);
        } else if (drawer_drag == DRAWER_DRAG_CLOSE) {
            drawer_set_offset_value(drawer_drag_origin + dy);
        } else if (drawer_shown) {
            if (start.y < DRAWER_HEIGHT && dy <= -DRAG_THRESHOLD && abs(dy) > abs(distance)) {
                lv_indev_wait_release(lv_indev_get_act());
                drawer_drag = DRAWER_DRAG_CLOSE;
                drawer_drag_origin = drawer_offset;
                drawer_set_offset_value(drawer_drag_origin + dy);
            }
        } else if (from_top && !consumed) {
            if (dy >= DRAG_THRESHOLD && dy > abs(distance)) {
                lv_indev_wait_release(lv_indev_get_act());
                drawer_drag = DRAWER_DRAG_OPEN;
                drawer_drag_origin = 0;
                on_list = false;
                from_edge = false;
                drawer_begin_pull();
                drawer_set_offset_value(dy);
            }
        }
        if (drawer_drag == DRAWER_DRAG_NONE) {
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
        }
        pressed = true;
    } else {
        uint32_t gesture_elapsed = lv_tick_elaps(press_tick);
        if (drawer_drag == DRAWER_DRAG_OPEN || drawer_drag == DRAWER_DRAG_CLOSE) {
            int dy = point.y - start.y;
            bool opening = drawer_drag == DRAWER_DRAG_OPEN;
            drawer_set_offset_value(opening ? dy : drawer_drag_origin + dy);
            drawer_finish_drag(drawer_drag_should_open(opening, dy, gesture_elapsed));
        } else if (pressed && !consumed) {
            int distance = point.x - start.x;
            int dy = point.y - start.y;
            bool vertical = abs(dy) > abs(distance);
            if (drawer_shown && dy <= -DRAG_THRESHOLD * 3 && vertical) {
                lv_indev_wait_release(lv_indev_get_act());
                drawer_drag_origin = drawer_offset;
                drawer_set_offset_value(drawer_drag_origin + dy);
                drawer_finish_drag(drawer_drag_should_open(false, dy, gesture_elapsed));
            } else if (!drawer_shown && from_top && dy >= DRAG_THRESHOLD * 3 && vertical) {
                lv_indev_wait_release(lv_indev_get_act());
                from_edge = false;
                on_list = false;
                drawer_begin_pull();
                drawer_set_offset_value(dy);
                drawer_finish_drag(drawer_drag_should_open(true, dy, gesture_elapsed));
            } else {
                bool valid = from_edge && abs(point.y - start.y) <= MAX_VERTICAL_DRIFT;
                if (valid && distance >= BACK_SWIPE)
                    lv_indev_wait_release(lv_indev_get_act());
                bool went_back = valid && distance >= BACK_SWIPE && ui_back_on_swipe();
                if (!went_back)
                    ui_edge_swipe_release(valid && distance >= EXIT_SWIPE);
            }
        }
        consumed = false;
        pressed = false;
        from_edge = false;
        from_top = false;
        drawer_drag = DRAWER_DRAG_NONE;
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

    exit_question_label = make_label(exit_panel, T(EXIT_PODCASTS), font_title,
                                     COL_TEXT, 8, 30, 220);
    lv_obj_set_style_text_align(exit_question_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_t *yes = exit_button(exit_panel, T(EXIT), 96, COL_EXIT_PINK, COL_EXIT_SLAB,
                                COL_EXIT_SLAB_HI, confirm_exit);
    lv_obj_t *no = exit_button(exit_panel, T(CANCEL), 154, 0xFFFFFF, COL_EXIT_PINK,
                               COL_EXIT_PINK_HI, cancel_exit);
    exit_yes_label = lv_obj_get_child(yes, 0);
    exit_no_label = lv_obj_get_child(no, 0);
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

static void set_tab_label(lv_obj_t *label, const char *text)
{
    lv_label_set_text(label, text);
    const lv_font_t *font = font_body;
    if (lv_txt_get_width(text, (uint32_t)strlen(text), font, 0, LV_TEXT_FLAG_NONE) > 114)
        font = font_small;
    lv_obj_set_style_text_font(label, font, 0);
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

    home_title = make_title(home_screen, T(APP_NAME));
    make_search_icon(home_screen, 252, 32, action_size, home_search_clicked);

    for (int i = 0; i < 2; ++i) {
        const char *tab_text = i == 0 ? T(TAB_SUBSCRIPTIONS) : T(TAB_DOWNLOADS);
        lv_obj_t *tab = lv_btn_create(home_screen);
        lv_obj_set_size(tab, 122, 38);
        lv_obj_set_pos(tab, i == 0 ? 55 : 183, 74);
        lv_obj_set_style_radius(tab, 16, 0);
        lv_obj_set_style_shadow_width(tab, 0, 0);
        lv_obj_set_style_pad_all(tab, 0, 0);
        lv_obj_set_style_bg_color(tab, lv_color_hex(COL_CARD), 0);
        lv_obj_set_style_bg_color(tab, lv_color_hex(COL_CARD_HI), LV_STATE_PRESSED);
        lv_obj_t *label = lv_label_create(tab);
        set_tab_label(label, tab_text);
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

    podcast_filter_field = make_search_field(podcast_filter_overlay, T(FIND_EPISODES), 63);
    lv_obj_add_event_cb(podcast_filter_field, podcast_filter_apply, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(podcast_filter_field, podcast_filter_cancel, LV_EVENT_CANCEL, NULL);
    text_keyboard_create(&podcast_filter_keys, podcast_filter_overlay, podcast_filter_field, font_body, true);
    lv_obj_align(podcast_filter_keys.matrix, LV_ALIGN_TOP_MID, 0, 98);

    podcast_filter_apply_button = make_round_button(podcast_filter_overlay, T(SEARCH), 0, 0, 154, 42, font_body,
                                                    COL_INK, COL_ACCENT, podcast_filter_apply, NULL);
    lv_obj_align(podcast_filter_apply_button, LV_ALIGN_TOP_MID, 0, 273);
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
    search_field = make_search_field(search_screen, T(TITLE_OR_RSS), 255);
    lv_obj_add_event_cb(search_field, search_field_clicked, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(search_field, search_field_ready, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(search_field, search_field_cancel, LV_EVENT_CANCEL, NULL);

    search_results = make_list(search_screen, 32, 83, 296);

    text_keyboard_create(&search_keys, search_screen, search_field, font_body, true);
    lv_obj_align(search_keys.matrix, LV_ALIGN_TOP_MID, 0, 98);
    lv_obj_add_flag(search_keys.matrix, LV_OBJ_FLAG_HIDDEN);

    search_button = make_round_button(search_screen, T(SEARCH), 0, 0, 154, 42, font_body, COL_INK,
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
    localization_init();
    text_keyboard_settings_init();
    backend_init();
    init_fonts();

    build_home_screen();
    build_podcast_screen();
    build_episode_screen();
    build_search_screen();

    status_bar_create();
    build_exit_dialog();
    drawer_build();

    current = SCR_HOME;
    lv_scr_load(home_screen);
    render_home();
    radio_ui_restore_wifi(home_screen, font_body);
}

const char *ui_screen_name(void)
{
    if (drawer_shown) {
        if (drawer_view == DRAWER_VIEW_LANGUAGE)
            return "language";
        if (drawer_view == DRAWER_VIEW_LAYOUTS)
            return "keyboard-layouts";
        return "settings";
    }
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
    for (int i = 0; i < owned_font_count; ++i) {
        if (owned_fonts[i]) {
            lv_ft_font_destroy(owned_fonts[i]);
            owned_fonts[i] = NULL;
        }
    }
    owned_font_count = 0;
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
