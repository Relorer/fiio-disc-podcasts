#ifndef FIO_DISC_PODCASTS_COVER_SHRINK_H
#define FIO_DISC_PODCASTS_COVER_SHRINK_H

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Box-filters a JPEG or PNG cover down so neither axis exceeds max_side and
 * returns it as a PNG. Returns false with *out left NULL when the image
 * already fits, is not a supported format, is too large to decode safely or
 * decoding/encoding fails; the caller then keeps the original bytes. On
 * success *out points to a malloc'd buffer the caller must free. */
bool cover_shrink(const unsigned char *data, size_t size, int max_side,
                  unsigned char **out, size_t *out_size);

#ifdef __cplusplus
}
#endif

#endif
