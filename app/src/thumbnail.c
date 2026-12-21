#include "thumbnail.h"
#include "lvgl/src/extra/libs/sjpg/tjpgd.h"
#include "lvgl/src/extra/libs/png/lodepng.h"
#include "stb_image.h"
#include "jpeg_stb.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <pthread.h>
#include <stdatomic.h>
#endif

#if LV_COLOR_DEPTH != 32 || !LV_MEM_CUSTOM
#error Thumbnails require the device SDK 32-bit pixels and system allocator
#endif

typedef struct {
    char base[ART_BASE_SIZE];
    lv_color_t pixels[AVATAR_SIZE * AVATAR_SIZE];
    lv_img_dsc_t descriptor;
    unsigned refs, used;
    int revision;
    bool valid;
} thumbnail;

static thumbnail cache[32];
static unsigned sequence;
static thumbnail *loading;
#ifndef _WIN32
static pthread_t worker;
static atomic_bool complete;
#endif

typedef struct {
    FILE *file;
    thumbnail *target;
    int x[AVATAR_SIZE], y[AVATAR_SIZE];
} sampler;

static void crop(sampler *s, int w, int h)
{
    int side = LV_MIN(w, h);
    for (int i = 0; i < AVATAR_SIZE; ++i) {
        int offset = (2 * i + 1) * side / (2 * AVATAR_SIZE);
        s->x[i] = (w - side) / 2 + offset;
        s->y[i] = (h - side) / 2 + offset;
    }
}

static size_t read_jpeg(JDEC *decoder, uint8_t *buffer, size_t count)
{
    FILE *file = ((sampler *)decoder->device)->file;
    if (buffer)
        return fread(buffer, 1, count, file);
    return fseek(file, (long)count, SEEK_CUR) == 0 ? count : 0;
}

static int sample_block(JDEC *decoder, void *data, JRECT *rect)
{
    sampler *s = decoder->device;
    for (int y = 0; y < AVATAR_SIZE && s->y[y] <= rect->bottom; ++y) {
        if (s->y[y] < rect->top)
            continue;
        for (int x = 0; x < AVATAR_SIZE && s->x[x] <= rect->right; ++x) {
            if (s->x[x] < rect->left)
                continue;
            int index = (s->y[y] - rect->top) * (rect->right - rect->left + 1) + s->x[x] - rect->left;
            uint8_t *rgb = (uint8_t *)data + index * 3;
            s->target->pixels[y * AVATAR_SIZE + x] = lv_color_make(rgb[0], rgb[1], rgb[2]);
        }
    }
    return 1;
}

// A progressive 4:4:4 JPEG needs about 12 bytes per pixel in stb_image
// (coefficients, component planes and RGB). Keep full-frame thumbnail
// decodes near 12 MiB and use block averages for larger progressive covers.
enum { THUMB_FULL_MAX_PIXELS = 1024 * 1024 };

static bool decode_jpeg_fallback(sampler *s)
{
    if (fseek(s->file, 0, SEEK_END))
        return false;
    long length = ftell(s->file);
    if (length <= 0 || length > 8388608)
        return false;
    rewind(s->file);
    unsigned char *data = malloc(length);
    if (!data)
        return false;
    bool read_ok = fread(data, length, 1, s->file) == 1;
    int w = 0, h = 0, components = 0;
    bool valid = read_ok && stbi_info_from_memory(data, (int)length, &w, &h, &components) &&
                 w > 0 && h > 0 && w <= 9000000 / h;
    unsigned char *rgb = NULL;
    if (valid && w > THUMB_FULL_MAX_PIXELS / h)
        rgb = jpeg_dc_preview(data, (int)length, &w, &h);
    else if (valid)
        rgb = stbi_load_from_memory(data, (int)length, &w, &h, &components, 3);
    free(data);
    if (!rgb)
        return false;
    int side = LV_MIN(w, h);
    int left = (w - side) / 2, top = (h - side) / 2;
    for (int y = 0; y < AVATAR_SIZE; ++y) {
        int y0 = top + y * side / AVATAR_SIZE;
        int y1 = top + (y + 1) * side / AVATAR_SIZE;
        for (int x = 0; x < AVATAR_SIZE; ++x) {
            int x0 = left + x * side / AVATAR_SIZE;
            int x1 = left + (x + 1) * side / AVATAR_SIZE;
            unsigned sum[3] = {0}, count = 0;
            for (int iy = y0; iy < LV_MAX(y0 + 1, y1); ++iy) {
                for (int ix = x0; ix < LV_MAX(x0 + 1, x1); ++ix) {
                    const unsigned char *pixel = rgb + 3 * (iy * w + ix);
                    for (int c = 0; c < 3; ++c)
                        sum[c] += pixel[c];
                    ++count;
                }
            }
            s->target->pixels[y * AVATAR_SIZE + x] =
                lv_color_make(sum[0] / count, sum[1] / count, sum[2] / count);
        }
    }
    stbi_image_free(rgb);
    return true;
}

static bool decode_jpeg(sampler *s)
{
    uint32_t work[1024];
    JDEC jd;
    if (jd_prepare(&jd, read_jpeg, work, sizeof(work), s) == JDR_OK &&
        jd.width && jd.height && jd.width <= 9000000 / jd.height) {
        int shift = 0;
        while (shift < 3 && (LV_MIN(jd.width, jd.height) >> (shift + 1)) >= AVATAR_SIZE)
            ++shift;
        crop(s, jd.width >> shift, jd.height >> shift);
        if (jd_decomp(&jd, sample_block, shift) == JDR_OK)
            return true;
    }
    return decode_jpeg_fallback(s);
}

static bool decode_png(sampler *s)
{
    if (fseek(s->file, 0, SEEK_END))
        return false;
    long length = ftell(s->file);
    if (length <= 0 || length > 8388608)
        return false;
    rewind(s->file);
    unsigned char *data = malloc(length), *rgba = NULL;
    if (!data)
        return false;
    unsigned w = 0, h = 0;
    LodePNGState state;
    lodepng_state_init(&state);
    bool ok = fread(data, length, 1, s->file) == 1 &&
              !lodepng_inspect(&w, &h, &state, data, length) && w && h && w <= 9000000 / h &&
              !lodepng_decode32(&rgba, &w, &h, data, length);
    lodepng_state_cleanup(&state);
    free(data);
    if (ok) {
        crop(s, w, h);
        for (int y = 0; y < AVATAR_SIZE; ++y)
            for (int x = 0; x < AVATAR_SIZE; ++x) {
                unsigned char *p = rgba + 4 * (s->y[y] * w + s->x[x]);
                lv_color_t color = lv_color_make(p[0], p[1], p[2]);
                color.ch.alpha = p[3];
                s->target->pixels[y * AVATAR_SIZE + x] = color;
            }
    }
    free(rgba);
    return ok;
}

// Only plain memory, codec functions and stdio here. LVGL objects stay on the UI thread.
static void *load(void *arg)
{
    thumbnail *t = arg;
    char path[ART_BASE_SIZE + 24], tmp[ART_BASE_SIZE + 24];
    snprintf(path, sizeof(path), "%s.38bgra", t->base);
    FILE *f = fopen(path, "rb");
    if (f) {
        t->valid = fread(t->pixels, sizeof(t->pixels), 1, f) == 1 && fgetc(f) == EOF;
        fclose(f);
    }
    if (!t->valid) {
        sampler s = {.target = t};
        for (int png = 0; png < 2 && !t->valid; ++png) {
            snprintf(tmp, sizeof(tmp), "%s.%s", t->base, png ? "png" : "jpg");
            s.file = fopen(tmp, "rb");
            if (!s.file)
                continue;
            t->valid = png ? decode_png(&s) : decode_jpeg(&s);
            fclose(s.file);
        }
        if (t->valid) {
            snprintf(tmp, sizeof(tmp), "%s.38bgra.tmp", t->base);
            f = fopen(tmp, "wb");
            if (f) {
                bool ok = fwrite(t->pixels, sizeof(t->pixels), 1, f) == 1;
                if (fclose(f) || !ok || rename(tmp, path))
                    remove(tmp);
            }
        }
    }
#ifndef _WIN32
    atomic_store(&complete, true);
#endif
    return NULL;
}

static void release(lv_event_t *event)
{
    thumbnail *t = lv_event_get_user_data(event);
    --t->refs;
}

static void finish_load(void)
{
#ifndef _WIN32
    if (loading)
        pthread_join(worker, NULL);
#endif
    loading = NULL;
}

void thumbnail_shutdown(void)
{
    finish_load();
}

bool thumbnail_show(lv_obj_t *avatar, const char *base, const char *fallback, int revision)
{
#ifndef _WIN32
    if (loading && atomic_load(&complete))
        finish_load();
#endif
    if (!*base)
        return true;
    thumbnail *slot = NULL;
    for (size_t i = 0; i < sizeof(cache) / sizeof(cache[0]); ++i) {
        thumbnail *t = &cache[i];
        if (loading == t)
            continue;
        if (!strcmp(base, t->base)) {
            t->used = ++sequence;
            if (t->valid) {
                lv_obj_t *existing = lv_obj_get_child(avatar, 0);
                if (existing && lv_obj_check_type(existing, &lv_img_class) &&
                    lv_img_get_src(existing) == &t->descriptor)
                    return true;
                ++t->refs;
                lv_obj_clean(avatar);
                lv_obj_t *image = lv_img_create(avatar);
                lv_img_set_src(image, &t->descriptor);
                lv_obj_center(image);
                lv_obj_add_event_cb(image, release, LV_EVENT_DELETE, t);
                return true;
            }
            if (t->revision == revision)
                return !fallback || thumbnail_show(avatar, fallback, NULL, revision);
            slot = t;
            break;
        }
        if (!t->refs && (!slot || t->used < slot->used))
            slot = t;
    }
    if (loading || !slot)
        return false;
    if (slot->valid)
        lv_img_cache_invalidate_src(&slot->descriptor);
    slot->valid = false;
    slot->revision = revision;
    slot->used = ++sequence;
    snprintf(slot->base, sizeof(slot->base), "%s", base);
    slot->descriptor = (lv_img_dsc_t){
        .header = {.cf = LV_IMG_CF_TRUE_COLOR_ALPHA, .w = AVATAR_SIZE, .h = AVATAR_SIZE},
        .data_size = sizeof(slot->pixels), .data = (const uint8_t *)slot->pixels
    };
#ifdef _WIN32
    load(slot);
#else
    atomic_store(&complete, false);
    if (!pthread_create(&worker, NULL, load, slot))
        loading = slot;
#endif
    return false;
}
