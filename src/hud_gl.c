/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

/* The marks of the head-up display (scene_frame.h), smooth at any size. */

#include "gl_private.h"
#include "scene_frame.h"
#include "scene_motion.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* A mark is a rectangle: a line has its place along and across it, from the
 * middle, and a glyph its place in the texture. */
typedef struct {
    float x, y;
    float u, v;
    float length, width;        /* half of a line, 0 for a glyph */
    float dashed;
} HudVert;

/* As in the message: the ends of a line, or the middle of a glyph twice. */
typedef struct {
    float at[4], before[4];     /* x, y, x, y now and a step ago */
    uint32_t flags, size;
    int cell;
} HudMark;

enum { ATLAS = 512, CELL = 8 * SCENE_GLYPH_BYTES + 2, CELLS = ATLAS / CELL };

struct HudGl {
    unsigned prog, vbo, atlas;
    int u_matrix, u_place, u_view, u_glass, u_size, u_ink;
    int verts, count, count_before;
    HudMark *marks, *before;    /* of this step and the one before */
    struct scene_ladder ladder, ladder_before, drawn;   /* as the marks are, rounded */
    float place[2], size[2], focal, top;
    unsigned ink;
    HudVert *data;
    unsigned char texels[ATLAS * ATLAS];
};

static const char *HUD_VS =
    "#version 330 core\n"
    "layout(location=0) in vec2 a_pos;\n"
    "layout(location=1) in vec2 a_local;\n"
    "layout(location=2) in vec3 a_shape;\n"
    "uniform mat4 matrix;\n"
    "uniform vec3 place, view;\n"         /* the corner; focal, top */
    "uniform vec3 glass;\n"               /* the middle of the picture on it, from the eye */
    "out vec2 local, pos;\n"
    "flat out vec3 shape;\n"
    "void main() {\n"
    "  vec2 p = a_pos + place.xy;\n"
    "  vec3 ray = vec3(p.x / view.x, (view.y - p.y) / view.x, 1.0);\n"
    /* Marks are far away. This is where they shine through the glass. */
    "  vec2 at = ray.xy * (view.x + glass.z) - glass.xy;\n"
    "  pos = vec2(at.x, view.y - at.y) - place.xy;\n"
    "  local = a_local;\n"
    "  shape = a_shape;\n"
    "  gl_Position = matrix * vec4(ray, 1.0);\n"
    "}\n";

static const char *HUD_FS =
    "#version 330 core\n"
    "in vec2 local, pos;\n"
    "flat in vec3 shape;\n"
    "uniform sampler2D atlas;\n"
    "uniform vec3 ink, size;\n"
    "out vec4 frag_color;\n"
    "void main() {\n"
    "  vec2 pixel = max(vec2(length(vec2(dFdx(local.x), dFdy(local.x))),\n"
    "                        length(vec2(dFdx(local.y), dFdy(local.y)))), vec2(1e-6));\n"
    "  float cover;\n"
    "  if (shape.x > 0.0) {\n"
    "    vec2 inside = clamp((shape.xy - abs(local)) / pixel + 0.5, 0.0, 1.0);\n"
    "    cover = inside.x * inside.y;\n"
    "    if (shape.z > 0.0) {\n"
    "      float to = abs(mod(local.x + shape.x, 4.0) - 1.0);\n"
    "      cover *= clamp((1.0 - min(to, 4.0 - to)) / pixel.x + 0.5, 0.0, 1.0);\n"
    "    }\n"
    "  } else {\n"
    /* Sharp squares, only their edges are smooth. */
    "    vec2 base = floor(local - 0.5) + 0.5;\n"
    "    vec2 at = base + clamp((local - base - 0.5) / pixel + 0.5, 0.0, 1.0);\n"
    "    cover = texture(atlas, at / vec2(textureSize(atlas, 0))).r;\n"
    "  }\n"
    "  if (any(lessThan(pos, vec2(-0.5))) || any(greaterThan(pos, size.xy + 0.5))) discard;\n"
    "  frag_color = vec4(ink, 1.0) * cover;\n"
    "}\n";

int hud_gl_open(GlView *v)
{
    struct HudGl *h = calloc(1, sizeof *h);
    if (!h) return -1;
    v->hud = h;
    if (gl_link(v, HUD_VS, HUD_FS, NULL, 0, &h->prog) != 0) return -1;
    v->gl.UseProgram(h->prog);
    v->gl.Uniform1i(gl_uniform(v, h->prog, "atlas"), 0);
    h->u_matrix = gl_uniform(v, h->prog, "matrix");
    h->u_place = gl_uniform(v, h->prog, "place");
    h->u_view = gl_uniform(v, h->prog, "view");
    h->u_glass = gl_uniform(v, h->prog, "glass");
    h->u_size = gl_uniform(v, h->prog, "size");
    h->u_ink = gl_uniform(v, h->prog, "ink");
    v->gl.GenBuffers(1, &h->vbo);
    v->gl.GenTextures(1, &h->atlas);
    return gl_ok(v, "head-up display setup");
}

void hud_gl_close(GlView *v)
{
    struct HudGl *h = v->hud;
    if (!h) return;
    if (h->vbo) v->gl.DeleteBuffers(1, &h->vbo);
    if (h->prog) v->gl.DeleteProgram(h->prog);
    if (h->atlas) v->gl.DeleteTextures(1, &h->atlas);
    free(h->data);
    free(h->marks);
    free(h->before);
    free(h);
    v->hud = NULL;
}

static float low(uint32_t word)
{
    return (float)(int16_t)word;
}

static float high(uint32_t word)
{
    return (float)(int16_t)(word >> 16);
}

/* Two triangles around the middle X, Y. RIGHT is half of the way along it, and
 * DOWN the same across. U, V are half of the way in the texture or line. */
static void put_quad(struct HudGl *h, HudVert middle, const float right[2], const float down[2],
                     float u, float v)
{
    static const signed char corner[6][2] = {{-1,-1}, {1,-1}, {1,1}, {-1,-1}, {1,1}, {-1,1}};
    for (int i = 0; i < 6; ++i) {
        HudVert p = middle;
        p.x += corner[i][0] * right[0] + corner[i][1] * down[0];
        p.y += corner[i][0] * right[1] + corner[i][1] * down[1];
        p.u += corner[i][0] * u;
        p.v += corner[i][1] * v;
        h->data[h->verts++] = p;
    }
}

static void put_line(struct HudGl *h, const float at[4], bool dashed)
{
    float length = hypotf(at[2] - at[0], at[3] - at[1]), x = 1, y = 0;
    if (length > 0) x = (at[2] - at[0]) / length, y = (at[3] - at[1]) / length;
    /* The ends are the middles of pixels. Leave room for smooth edges. */
    const float around = 2;
    HudVert middle = {.x = (at[0] + at[2]) / 2, .y = (at[1] + at[3]) / 2, .length = length / 2 + 0.5f,
                      .width = 0.5f, .dashed = dashed};
    float u = middle.length + around, v = middle.width + around;
    put_quad(h, middle, (float[2]){x * u, y * u}, (float[2]){-y * v, x * v}, u, v);
}

static void put_glyph(struct HudGl *h, const HudMark *m, const float at[2])
{
    float w = 4.0f * (m->size & 0xff), r = (m->size >> 16) / 2.0f;
    HudVert middle = {.x = at[0], .y = at[1], .u = (float)(m->cell % CELLS * CELL + 1) + w,
                      .v = (float)(m->cell / CELLS * CELL + 1) + r};
    put_quad(h, middle, (float[2]){w + 1, 0}, (float[2]){0, r + 1}, w + 1, r + 1);
}

/* CELL is a place in the texture that is still free. */
static void fill_cell(struct HudGl *h, const uint32_t *bits, int bytes, int rows, int cell)
{
    int left = cell % CELLS * CELL + 1, top = cell / CELLS * CELL + 1;
    for (int row = 0; row < rows; ++row)
        for (int i = 0; i < 8 * bytes; ++i) {
            int n = row * bytes + i / 8;
            unsigned byte = bits[n / 4] >> 8 * (n % 4);
            h->texels[(top + row) * ATLAS + left + i] = byte & (0x80u >> i % 8) ? 255 : 0;
        }
}

/* Where the marks were a step ago. Those of a part keep their order, but some
 * can come or go: then they are too far away. */
static void find_before(struct HudGl *h)
{
    for (int i = 0; i < h->count; ++i) {
        HudMark *m = &h->marks[i];
        memcpy(m->before, m->at, sizeof m->at);
        if (!(m->flags & SCENE_MARK_MOVES)) continue;
        int nth = 0, k = 0;
        for (int n = 0; n < i; ++n) nth += h->marks[n].flags == m->flags;
        for (; k < h->count_before; ++k)
            if (h->before[k].flags == m->flags && !nth--) break;
        if (k == h->count_before) continue;
        const float *old = h->before[k].at;
        float far = 0;
        for (int n = 0; n < 4; ++n) far = fmaxf(far, fabsf(old[n] - m->at[n]));
        /* About 7 degrees. */
        if (far < h->focal / 8) memcpy(m->before, old, sizeof m->before);
    }
}

/* Put all marks where they are at a time between the last two steps. */
static void lay_out(GlView *v, float time)
{
    struct HudGl *h = v->hud;
    struct scene_ladder ladder = scene_ladder_at(&h->ladder_before, &h->ladder, time);
    h->verts = 0;
    for (int i = 0; i < h->count; ++i) {
        const HudMark *m = &h->marks[i];
        float at[4];
        for (int k = 0; k < 4; ++k) at[k] = m->before[k] + time * (m->at[k] - m->before[k]);
        if (m->flags & SCENE_MARK_ON_LADDER)
            for (int k = 0; k < 4; k += 2) scene_ladder_move(&h->drawn, &ladder, m->at + k, at + k);
        if ((m->flags & 0xff) == SCENE_MARK_GLYPH) put_glyph(h, m, at);
        else put_line(h, at, (m->flags & 0xff) == SCENE_MARK_DASHED);
    }
    v->gl.BindBuffer(GL_ARRAY_BUFFER, h->vbo);
    v->gl.BufferData(GL_ARRAY_BUFFER, (ptrdiff_t)(h->verts * sizeof *h->data), h->data, GL_STREAM_DRAW);
}

/* Returns how many words the marks have, or -1. */
static int read_marks(struct HudGl *h, const uint32_t *words, unsigned count, unsigned marks)
{
    unsigned at = 0;
    int cells = 0;
    for (unsigned i = 0; i < marks; ++i) {
        if (count - at < SCENE_MARK_WORDS) return -1;
        const uint32_t *mark = words + at;
        unsigned kind = mark[0] & 0xff;
        HudMark m = {.flags = mark[0], .size = mark[2]};
        at += SCENE_MARK_WORDS;
        if (kind < SCENE_MARK_GLYPH) {
            for (int k = 0; k < 4; ++k)
                m.at[k] = (k & 1 ? high(mark[1 + k / 2]) : low(mark[1 + k / 2])) / 16;
        } else if (kind == SCENE_MARK_GLYPH) {
            unsigned bytes = mark[2] & 0xff, rows = mark[2] >> 16;
            if (bytes < 1 || bytes > SCENE_GLYPH_BYTES || rows < 1 || rows > SCENE_GLYPH_ROWS) return -1;
            unsigned size = (bytes * rows + 3) / 4;
            if (count - at < size) return -1;
            at += size;
            if (cells == CELLS * CELLS) continue;
            fill_cell(h, mark + SCENE_MARK_WORDS, (int)bytes, (int)rows, cells);
            m.cell = cells++;
            m.at[0] = m.at[2] = low(mark[1]) + (mark[2] >> 8 & 15) / 16.0f + 4.0f * bytes;
            m.at[1] = m.at[3] = high(mark[1]) + (mark[2] >> 12 & 15) / 16.0f + rows / 2.0f;
        } else if (kind == SCENE_MARK_LADDER) {
            const float turn = 6.2831853f / 65536;
            h->ladder = (struct scene_ladder){low(mark[1]), high(mark[1]), low(mark[2]) * turn,
                                              high(mark[2]) * turn, (mark[0] >> 16) / 6.2831853f};
            if (h->ladder.scale <= 0) return -1;
            h->drawn = h->ladder;
            h->drawn.pitch -= (mark[0] >> 8 & 0xff) / 256.0f / h->ladder.scale;
            continue;
        } else {
            return -1;
        }
        h->marks[h->count++] = m;
    }
    return (int)at;
}

int hud_gl_read(GlView *v, const uint32_t *head, const uint32_t *words, unsigned count)
{
    struct HudGl *h = v->hud;
    unsigned marks = head[SCENE_MARKS];
    HudMark *spare = h->before;
    h->before = h->marks;
    h->count_before = h->count;
    h->marks = spare;
    h->count = 0;
    h->ladder_before = h->ladder;
    h->ladder = (struct scene_ladder){0};
    if (!marks) return 0;
    h->place[0] = low(head[SCENE_HUD_PLACE]);
    h->place[1] = high(head[SCENE_HUD_PLACE]);
    h->size[0] = low(head[SCENE_HUD_SIZE]);
    h->size[1] = high(head[SCENE_HUD_SIZE]);
    h->focal = low(head[SCENE_HUD_VIEW]);
    h->top = high(head[SCENE_HUD_VIEW]);
    h->ink = head[SCENE_HUD_INK] & 255;
    if (h->focal <= 0 || marks > count / SCENE_MARK_WORDS) return -1;
    HudMark *fresh = realloc(h->marks, marks * sizeof *fresh);
    if (!fresh) return -1;
    h->marks = fresh;
    HudVert *data = realloc(h->data, 6 * marks * sizeof *data);
    if (!data) return -1;
    h->data = data;
    memset(h->texels, 0, sizeof h->texels);
    int used = read_marks(h, words, count, marks);
    if (used < 0) {
        h->count = 0;
        return -1;
    }
    find_before(h);
    v->gl.ActiveTexture(GL_TEXTURE0);
    v->gl.BindTexture(GL_TEXTURE_2D, h->atlas);
    v->gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    v->gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    v->gl.TexImage2D(GL_TEXTURE_2D, 0, GL_R8, ATLAS, ATLAS, 0, GL_RED, GL_UNSIGNED_BYTE, h->texels);
    return used;
}

static void draw(GlView *v, const float matrix[16], const float glass[3],
                 const unsigned char *palette)
{
    struct HudGl *h = v->hud;
    const int stride = (int)sizeof(HudVert);
    const unsigned char *ink = palette + 4 * h->ink;
    lay_out(v, scene_gl_part(v));
    v->gl.UseProgram(h->prog);
    v->gl.UniformMatrix4fv(h->u_matrix, 1, 0, matrix);
    v->gl.Uniform3f(h->u_place, h->place[0], h->place[1], 0);
    v->gl.Uniform3f(h->u_view, h->focal, h->top, 0);
    v->gl.Uniform3f(h->u_glass, glass[0] * h->focal, glass[1] * h->focal, glass[2] * h->focal);
    v->gl.Uniform3f(h->u_size, h->size[0], h->size[1], 0);
    v->gl.Uniform3f(h->u_ink, ink[0] / 255.0f, ink[1] / 255.0f, ink[2] / 255.0f);
    v->gl.ActiveTexture(GL_TEXTURE0);
    v->gl.BindTexture(GL_TEXTURE_2D, h->atlas);
    v->gl.BindBuffer(GL_ARRAY_BUFFER, h->vbo);
    for (unsigned i = 0; i < 6; ++i) {
        if (i < 3) v->gl.EnableVertexAttribArray(i);
        else v->gl.DisableVertexAttribArray(i);
    }
    v->gl.VertexAttribPointer(0, 2, GL_FLOAT, 0, stride, (const void *)offsetof(HudVert, x));
    v->gl.VertexAttribPointer(1, 2, GL_FLOAT, 0, stride, (const void *)offsetof(HudVert, u));
    v->gl.VertexAttribPointer(2, 3, GL_FLOAT, 0, stride, (const void *)offsetof(HudVert, length));
    v->gl.Enable(GL_BLEND);
    v->gl.BlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    v->gl.DrawArrays(GL_TRIANGLES, 0, h->verts);
}

void hud_gl_draw(GlView *v, int width, int height, const unsigned char *palette)
{
    const struct HudGl *h = v->hud;
    if (!h->count) return;
    draw(v, (float[16]){2 * h->focal / width, 0, 0, 0,
                        0, 2 * h->focal / height, 0, 0,
                        0, 0, 0, 0,
                        0, 1 - 2 * h->top / height, 0, 1}, (float[3]){0}, palette);
    v->gl.Disable(GL_BLEND);
}

void hud_gl_draw_eye(GlView *v, const float matrix[16], const float glass[3],
                     const unsigned char *palette)
{
    if (v->hud->count) draw(v, matrix, glass, palette);
}
