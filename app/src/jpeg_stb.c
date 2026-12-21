/* stb_image implementation limited to JPEG decoding (baseline and progressive).
 * tjpgd (LV_USE_SJPG) rejects progressive JPEG, which common podcast artwork
 * uses. Upstream: https://github.com/nothings/stb — MIT or public domain,
 * see stb_image.h. */
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"
