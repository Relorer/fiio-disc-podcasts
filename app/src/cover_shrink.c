/* Downscale embedded cover art for the stock player. Feeds routinely serve
 * 3000x3000 artwork that players refuse to decode or render slowly, so covers
 * larger than the requested size are box-filtered to a PNG instead. JPEG
 * (baseline and progressive) decodes through stb_image, PNG through lodepng;
 * the tree has no JPEG encoder, so the result is always PNG. */
#include "cover_shrink.h"

#include "lvgl/src/extra/libs/png/lodepng.h"
#include "stb_image.h"

#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* Keep in sync with the guards in thumbnail.c and backend_net.cpp. */
#define COVER_MAX_PIXELS 9000000

static bool image_dimensions(const unsigned char *data, size_t size, bool png, unsigned *w, unsigned *h)
{
    if (png) {
        LodePNGState state;
        lodepng_state_init(&state);
        bool ok = lodepng_inspect(w, h, &state, data, size) == 0;
        lodepng_state_cleanup(&state);
        return ok;
    }
    if (size > 3 && data[0] == 0xFF && data[1] == 0xD8) {
        int x = 0, y = 0, components = 0;
        if (!stbi_info_from_memory(data, (int)size, &x, &y, &components) || x <= 0 || y <= 0)
            return false;
        *w = (unsigned)x;
        *h = (unsigned)y;
        return true;
    }
    return false;
}

/* Area-average filter; the output is always 8-bit RGBA. */
static unsigned char *box_filter(const unsigned char *src, unsigned sw, unsigned sh,
                                 unsigned in_channels, unsigned dw, unsigned dh)
{
    unsigned char *dst = malloc((size_t)dw * dh * 4);
    if (!dst)
        return NULL;
    for (unsigned y = 0; y < dh; ++y) {
        unsigned sy0 = (unsigned)((uint64_t)y * sh / dh);
        unsigned sy1 = (unsigned)((uint64_t)(y + 1) * sh / dh);
        for (unsigned x = 0; x < dw; ++x) {
            unsigned sx0 = (unsigned)((uint64_t)x * sw / dw);
            unsigned sx1 = (unsigned)((uint64_t)(x + 1) * sw / dw);
            unsigned long sum[4] = {0, 0, 0, 0};
            unsigned count = 0;
            for (unsigned sy = sy0; sy < sy1; ++sy) {
                const unsigned char *row = src + ((size_t)sy * sw) * in_channels;
                for (unsigned sx = sx0; sx < sx1; ++sx) {
                    const unsigned char *px = row + (size_t)sx * in_channels;
                    for (unsigned c = 0; c < in_channels; ++c)
                        sum[c] += px[c];
                    ++count;
                }
            }
            unsigned char *out = dst + ((size_t)y * dw + x) * 4;
            if (count) {
                for (unsigned c = 0; c < in_channels; ++c)
                    out[c] = (unsigned char)(sum[c] / count);
            }
            if (in_channels == 3)
                out[3] = 255;
        }
    }
    return dst;
}

bool cover_shrink(const unsigned char *data, size_t size, int max_side,
                  unsigned char **out, size_t *out_size)
{
    if (!out)
        return false;
    *out = NULL;
    if (!data || size > INT_MAX || max_side <= 0)
        return false;
    bool png = size >= 8 && memcmp(data, "\x89PNG\r\n\x1a\n", 8) == 0;
    unsigned w = 0, h = 0;
    if (!image_dimensions(data, size, png, &w, &h) || w == 0 || h == 0 ||
        w > COVER_MAX_PIXELS / h)
        return false;
    if (w <= (unsigned)max_side && h <= (unsigned)max_side)
        return false;

    unsigned dw = w >= h ? (unsigned)max_side : (unsigned)((uint64_t)w * max_side / h);
    unsigned dh = w >= h ? (unsigned)((uint64_t)h * max_side / w) : (unsigned)max_side;
    if (dw == 0)
        dw = 1;
    if (dh == 0)
        dh = 1;

    unsigned char *pixels = NULL;
    if (png) {
        if (lodepng_decode32(&pixels, &w, &h, data, size)) {
            free(pixels);
            return false;
        }
    } else {
        int x, y;
        pixels = stbi_load_from_memory(data, (int)size, &x, &y, NULL, 3);
        if (!pixels)
            return false;
    }
    unsigned char *filtered = box_filter(pixels, w, h, png ? 4 : 3, dw, dh);
    if (png)
        free(pixels);
    else
        stbi_image_free(pixels);
    if (!filtered)
        return false;

    unsigned char *encoded = NULL;
    size_t encoded_size = 0;
    bool ok = lodepng_encode32(&encoded, &encoded_size, filtered, dw, dh) == 0;
    free(filtered);
    if (!ok) {
        free(encoded);
        return false;
    }
    *out = encoded;
    if (out_size)
        *out_size = encoded_size;
    return true;
}
