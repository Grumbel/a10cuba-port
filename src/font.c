/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "font.h"

#include <math.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#define STB_TRUETYPE_IMPLEMENTATION
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wunused-function"
#include <stb_truetype.h>
#pragma GCC diagnostic pop

/* A10_FONT_DIR is share/fonts. */
#define EMBED(name, file)                                                                  \
    __asm__(".pushsection .rodata\n.balign 4\n" #name ":\n.incbin \"" A10_FONT_DIR "/" file \
            "\"\n.byte 0\n.popsection\n");                                                 \
    extern const unsigned char name[] __attribute__((visibility("hidden")))

EMBED(a10_font_plain, "B612-Regular.ttf");
EMBED(a10_font_bold, "B612-Bold.ttf");
EMBED(a10_font_mono, "B612Mono-Regular.ttf");

const unsigned char *font_file(enum font_face face)
{
    return face == FONT_BOLD ? a10_font_bold : face == FONT_MONO ? a10_font_mono : a10_font_plain;
}

static const stbtt_fontinfo *info_of(enum font_face face)
{
    static stbtt_fontinfo infos[FONT_FACES];
    static bool ready;
    for (int i = 0; !ready && i < FONT_FACES; ++i)
        if (!stbtt_InitFont(&infos[i], font_file((enum font_face)i), 0)) abort();
    ready = true;
    return &infos[face];
}

unsigned font_next(const char **text)
{
    const unsigned char *p = (const unsigned char *)*text;
    unsigned c = *p++;
    int more = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : 0;
    if (more) c &= 0x3fu >> more;
    while (more-- && (*p & 0xc0) == 0x80) c = c << 6 | (*p++ & 0x3f);
    *text = (const char *)p;
    return c;
}

float font_width(enum font_face face, float size, const char *text)
{
    const stbtt_fontinfo *info = info_of(face);
    int width = 0;
    while (*text) {
        int advance, bearing;
        stbtt_GetCodepointHMetrics(info, (int)font_next(&text), &advance, &bearing);
        width += advance;
    }
    return (float)width * stbtt_ScaleForMappingEmToPixels(info, size);
}

float font_drop(float size)
{
    int x0, y0, x1, y1;
    const stbtt_fontinfo *info = info_of(FONT_PLAIN);
    stbtt_GetCodepointBox(info, 'H', &x0, &y0, &x1, &y1);
    return (float)y1 / 2 * stbtt_ScaleForMappingEmToPixels(info, size);
}

void font_print(uint32_t *pixels, int width, int height, float x, float y, float size,
                enum font_face face, const char *text, uint32_t color)
{
    enum { SIDE = 128 };
    static unsigned char cover[SIDE * SIDE];
    const stbtt_fontinfo *info = info_of(face);
    float scale = stbtt_ScaleForMappingEmToPixels(info, size);
    int base = (int)lroundf(y + font_drop(size));
    while (*text) {
        int c = (int)font_next(&text), advance, bearing, x0, y0, x1, y1;
        float at = floorf(x), shift = x - at;
        stbtt_GetCodepointHMetrics(info, c, &advance, &bearing);
        stbtt_GetCodepointBitmapBoxSubpixel(info, c, scale, scale, shift, 0, &x0, &y0, &x1, &y1);
        x += (float)advance * scale;
        int w = x1 - x0, h = y1 - y0;
        if (w <= 0 || h <= 0 || w > SIDE || h > SIDE) continue;
        stbtt_MakeCodepointBitmapSubpixel(info, cover, w, h, w, scale, scale, shift, 0, c);
        for (int j = 0; j < h; ++j) {
            int py = base + y0 + j;
            if (py < 0 || py >= height) continue;
            for (int i = 0; i < w; ++i) {
                int px = (int)at + x0 + i;
                uint32_t a = cover[j * w + i] * (color >> 24) / 255, sum = 0;
                if (!a || px < 0 || px >= width) continue;
                uint32_t *out = &pixels[py * width + px];
                for (int s = 0; s < 32; s += 8) {
                    uint32_t ink = s == 24 ? 255 : color >> s & 0xff;
                    sum |= (ink * a + (*out >> s & 0xff) * (255 - a)) / 255 << s;
                }
                *out = sum;
            }
        }
    }
}
