/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "text.h"

#include <math.h>
#include <stb_truetype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Latin-1 and the punctuation that briefings use. */
enum { LATIN_FIRST = 32, LATIN = 224, SIGNS_FIRST = 0x2010, SIGNS = 0x2027 - 0x2010,
       GLYPHS = LATIN + SIGNS, SHEETS = 16, LARGEST = 160 };

/* All glyphs of one face at one size in pixels. */
struct sheet {
    SDL_Renderer *renderer;
    SDL_Texture *texture;
    enum font_face face;
    int size, side;             /* pixels per em, and of the texture */
    Uint64 used;
    stbtt_packedchar glyphs[GLYPHS];
};

static struct sheet sheets[SHEETS];

static bool fill_sheet(struct sheet *s)
{
    unsigned char *cover = NULL;
    uint32_t *pixels = NULL;
    bool ok = false;
    for (s->side = 256; !ok && s->side <= 4096; s->side *= 2) {
        stbtt_pack_context pack;
        size_t area = (size_t)s->side * (size_t)s->side;
        unsigned char *grown = realloc(cover, area);
        if (!grown) break;
        cover = grown;
        if (!stbtt_PackBegin(&pack, cover, s->side, s->side, 0, 1, NULL)) break;
        /* Three positions between two pixels keep the spacing even. */
        stbtt_PackSetOversampling(&pack, 3, 1);
        stbtt_pack_range ranges[2] = {
            {.font_size = STBTT_POINT_SIZE((float)s->size), .num_chars = LATIN,
             .first_unicode_codepoint_in_range = LATIN_FIRST, .chardata_for_range = s->glyphs},
            {.font_size = STBTT_POINT_SIZE((float)s->size), .num_chars = SIGNS,
             .first_unicode_codepoint_in_range = SIGNS_FIRST,
             .chardata_for_range = s->glyphs + LATIN}};
        ok = stbtt_PackFontRanges(&pack, font_file(s->face), 0, ranges, 2);
        stbtt_PackEnd(&pack);
        if (ok) break;
    }
    if (ok) {
        size_t area = (size_t)s->side * (size_t)s->side;
        pixels = malloc(area * sizeof *pixels);
        for (size_t i = 0; pixels && i < area; ++i)
            pixels[i] = SDL_Swap32BE(0xffffff00u | cover[i]);
        s->texture = pixels ? SDL_CreateTexture(s->renderer, SDL_PIXELFORMAT_RGBA32,
                                                SDL_TEXTUREACCESS_STATIC, s->side, s->side) : NULL;
        ok = s->texture && SDL_UpdateTexture(s->texture, NULL, pixels, s->side * 4) &&
             SDL_SetTextureBlendMode(s->texture, SDL_BLENDMODE_BLEND) &&
             SDL_SetTextureScaleMode(s->texture, SDL_SCALEMODE_LINEAR);
    }
    free(cover);
    free(pixels);
    return ok;
}

static struct sheet *find_sheet(SDL_Renderer *renderer, enum font_face face, int size)
{
    static Uint64 clock;
    struct sheet *oldest = &sheets[0];
    for (int i = 0; i < SHEETS; ++i) {
        struct sheet *s = &sheets[i];
        if (s->texture && s->renderer == renderer && s->face == face && s->size == size) {
            s->used = ++clock;
            return s;
        }
        if (s->used < oldest->used) oldest = s;
    }
    /* A destroyed renderer has taken its textures with it. */
    if (oldest->texture && oldest->renderer == renderer) SDL_DestroyTexture(oldest->texture);
    *oldest = (struct sheet){.renderer = renderer, .face = face, .size = size, .used = ++clock};
    return fill_sheet(oldest) ? oldest : NULL;
}

/* Pixels per logical unit. */
static float pixel_scale(SDL_Renderer *renderer)
{
    int w, h;
    SDL_FRect rect;
    SDL_RendererLogicalPresentation mode;
    if (SDL_GetRenderTarget(renderer) ||
        !SDL_GetRenderLogicalPresentation(renderer, &w, &h, &mode) ||
        mode == SDL_LOGICAL_PRESENTATION_DISABLED || w <= 0 ||
        !SDL_GetRenderLogicalPresentationRect(renderer, &rect) || rect.w <= 0) return 1;
    return rect.w / (float)w;
}

void text_draw(SDL_Renderer *renderer, float x, float y, float size, enum font_face face,
               const char *text)
{
    float scale = pixel_scale(renderer);
    int pixels = SDL_clamp((int)lroundf(size * scale), 6, LARGEST);
    struct sheet *s = *text ? find_sheet(renderer, face, pixels) : NULL;
    Uint8 r, g, b, a;
    if (!s) return;
    SDL_GetRenderDrawColor(renderer, &r, &g, &b, &a);
    SDL_SetTextureColorMod(s->texture, r, g, b);
    SDL_SetTextureAlphaMod(s->texture, a);
    /* The size was rounded: keep to the width that text_width promises. */
    float shrink = size / (float)pixels, pen = 0;
    float base = roundf((y + font_drop(size)) * scale) / scale;
    while (*text) {
        unsigned c = font_next(&text);
        unsigned i = c - LATIN_FIRST < LATIN ? c - LATIN_FIRST
                   : c - SIGNS_FIRST < SIGNS ? LATIN + c - SIGNS_FIRST : '?' - LATIN_FIRST;
        const stbtt_packedchar *p = &s->glyphs[i];
        SDL_FRect from = {p->x0, p->y0, (float)(p->x1 - p->x0), (float)(p->y1 - p->y0)};
        SDL_FRect to = {x + (pen + p->xoff) * shrink, base + roundf(p->yoff) / scale,
                        (p->xoff2 - p->xoff) * shrink, (p->yoff2 - p->yoff) / scale};
        if (from.w > 0 && from.h > 0) SDL_RenderTexture(renderer, s->texture, &from, &to);
        pen += p->xadvance;
    }
}

float text_width(float size, enum font_face face, const char *text)
{
    return font_width(face, size, text);
}

int text_wrap(SDL_Renderer *renderer, const char *p, float x, float y, float width,
              float size, float line, int first, int rows)
{
    char row[256];
    int n = 0;
    while (*p) {
        const char *end = p, *stop = NULL;
        while (*end && *end != '\n') {
            const char *next = end;
            font_next(&next);
            if (next - p >= (long)sizeof row) break;
            memcpy(row, p, (size_t)(next - p));
            row[next - p] = 0;
            if (*end == ' ') stop = end;
            else if (end > p && font_width(FONT_PLAIN, size, row) > width) break;
            end = next;
        }
        if (*end && *end != '\n' && *end != ' ' && stop && stop > p) end = stop;
        if (n >= first && n < first + rows) {
            snprintf(row, sizeof row, "%.*s", (int)(end - p), p);
            text_draw(renderer, x, y + line * (float)(n - first), size, FONT_PLAIN, row);
        }
        ++n;
        p = end;
        if (*p == ' ') ++p;
        if (*p == '\n') ++p;
    }
    return n;
}
