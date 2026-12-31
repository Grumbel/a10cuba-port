/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

/* The marks of the head-up display (scene_frame.h), smooth at any size. */

#include "gl_private.h"
#include "scene_frame.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* A mark is a rectangle: a line has its place along and across it, from the
 * middle, and a glyph its place in the texture. */
typedef struct {
    float x, y;
    float u, v;
    float length, width;        /* half of a line, 0 for a glyph */
    float dashed, moves;
} HudVert;

enum { ATLAS = 512, CELL = 8 * SCENE_GLYPH_BYTES + 2, CELLS = ATLAS / CELL };

struct HudGl {
    unsigned prog, vbo, atlas;
    int u_matrix, u_turn, u_place, u_view, u_glass, u_size, u_ink;
    int verts;
    float place[2], size[2], focal, top;
    unsigned ink;
    HudVert *data;
    unsigned char texels[ATLAS * ATLAS];
};

static const char *HUD_VS =
    "#version 330 core\n"
    "layout(location=0) in vec2 a_pos;\n"
    "layout(location=1) in vec2 a_local;\n"
    "layout(location=2) in vec4 a_shape;\n"
    "uniform mat4 matrix, turn;\n"
    "uniform vec3 place, view;\n"         /* the corner; focal, top */
    "uniform vec3 glass;\n"               /* the middle of the picture on it, from the eye */
    "out vec2 local, pos;\n"
    "flat out vec3 shape;\n"
    "void main() {\n"
    "  vec2 p = a_pos + place.xy;\n"
    "  vec3 ray = vec3(p.x / view.x, (view.y - p.y) / view.x, 1.0);\n"
    "  if (a_shape.w > 0.0) {\n"
    "    ray = mat3(turn) * ray;\n"
    "    ray /= ray.z;\n"
    "  }\n"
    /* Marks are far away. This is where they shine through the glass. */
    "  vec2 at = ray.xy * (view.x + glass.z) - glass.xy;\n"
    "  pos = vec2(at.x, view.y - at.y) - place.xy;\n"
    "  local = a_local;\n"
    "  shape = a_shape.xyz;\n"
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
    h->u_turn = gl_uniform(v, h->prog, "turn");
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

static void put_line(struct HudGl *h, const uint32_t *words, bool dashed, bool moves)
{
    float x0 = low(words[1]) / 16, y0 = high(words[1]) / 16;
    float x1 = low(words[2]) / 16, y1 = high(words[2]) / 16;
    float length = hypotf(x1 - x0, y1 - y0), x = 1, y = 0;
    if (length > 0) x = (x1 - x0) / length, y = (y1 - y0) / length;
    /* The ends are the middles of pixels. Leave room for smooth edges. */
    const float around = 2;
    HudVert middle = {.x = (x0 + x1) / 2, .y = (y0 + y1) / 2, .length = length / 2 + 0.5f,
                      .width = 0.5f, .dashed = dashed, .moves = moves};
    float u = middle.length + around, v = middle.width + around;
    put_quad(h, middle, (float[2]){x * u, y * u}, (float[2]){-y * v, x * v}, u, v);
}

/* CELL is a place in the texture that is still free. */
static void put_glyph(struct HudGl *h, const uint32_t *words, int cell, bool moves)
{
    int bytes = words[2] & 0xffff, rows = (int)(words[2] >> 16);
    int left = cell % CELLS * CELL + 1, top = cell / CELLS * CELL + 1;
    for (int row = 0; row < rows; ++row)
        for (int i = 0; i < 8 * bytes; ++i) {
            int n = row * bytes + i / 8;
            unsigned byte = words[SCENE_MARK_WORDS + n / 4] >> 8 * (n % 4);
            h->texels[(top + row) * ATLAS + left + i] = byte & (0x80u >> i % 8) ? 255 : 0;
        }
    float w = 4.0f * bytes, r = rows / 2.0f;
    HudVert middle = {.x = low(words[1]) + w, .y = high(words[1]) + r, .u = left + w,
                      .v = top + r, .moves = moves};
    put_quad(h, middle, (float[2]){w + 1, 0}, (float[2]){0, r + 1}, w + 1, r + 1);
}

int hud_gl_read(GlView *v, const uint32_t *head, const uint32_t *words, unsigned count)
{
    struct HudGl *h = v->hud;
    unsigned marks = head[SCENE_MARKS];
    h->verts = 0;
    if (!marks) return 0;
    h->place[0] = low(head[SCENE_HUD_PLACE]);
    h->place[1] = high(head[SCENE_HUD_PLACE]);
    h->size[0] = low(head[SCENE_HUD_SIZE]);
    h->size[1] = high(head[SCENE_HUD_SIZE]);
    h->focal = low(head[SCENE_HUD_VIEW]);
    h->top = high(head[SCENE_HUD_VIEW]);
    h->ink = head[SCENE_HUD_INK] & 255;
    if (h->focal <= 0 || marks > count / SCENE_MARK_WORDS) return -1;
    HudVert *data = realloc(h->data, 6 * marks * sizeof *data);
    if (!data) return -1;
    h->data = data;
    memset(h->texels, 0, sizeof h->texels);
    unsigned at = 0;
    int cells = 0;
    for (unsigned i = 0; i < marks; ++i) {
        if (count - at < SCENE_MARK_WORDS) break;
        const uint32_t *mark = words + at;
        unsigned kind = mark[0] & 0xff;
        bool moves = mark[0] & SCENE_MARK_MOVES;
        at += SCENE_MARK_WORDS;
        if (kind < SCENE_MARK_GLYPH) {
            put_line(h, mark, kind == SCENE_MARK_DASHED, moves);
        } else if (kind == SCENE_MARK_GLYPH) {
            unsigned bytes = mark[2] & 0xffff, rows = mark[2] >> 16;
            if (bytes < 1 || bytes > SCENE_GLYPH_BYTES || rows < 1 || rows > SCENE_GLYPH_ROWS) break;
            unsigned size = (bytes * rows + 3) / 4;
            if (count - at < size) break;
            at += size;
            if (cells < CELLS * CELLS) put_glyph(h, mark, cells++, moves);
        } else {
            break;
        }
        if (i + 1 < marks) continue;
        v->gl.BindBuffer(GL_ARRAY_BUFFER, h->vbo);
        v->gl.BufferData(GL_ARRAY_BUFFER, (ptrdiff_t)(h->verts * sizeof *data), data, GL_STREAM_DRAW);
        v->gl.ActiveTexture(GL_TEXTURE0);
        v->gl.BindTexture(GL_TEXTURE_2D, h->atlas);
        v->gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        v->gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        v->gl.TexImage2D(GL_TEXTURE_2D, 0, GL_R8, ATLAS, ATLAS, 0, GL_RED, GL_UNSIGNED_BYTE,
                         h->texels);
        return (int)at;
    }
    h->verts = 0;
    return -1;
}

static void draw(GlView *v, const float matrix[16], const float glass[3],
                 const unsigned char *palette)
{
    struct HudGl *h = v->hud;
    const int stride = (int)sizeof(HudVert);
    const unsigned char *ink = palette + 4 * h->ink;
    float turn[16] = {[15] = 1};
    scene_gl_turn(v, turn);
    v->gl.UseProgram(h->prog);
    v->gl.UniformMatrix4fv(h->u_matrix, 1, 0, matrix);
    v->gl.UniformMatrix4fv(h->u_turn, 1, 0, turn);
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
    v->gl.VertexAttribPointer(2, 4, GL_FLOAT, 0, stride, (const void *)offsetof(HudVert, length));
    v->gl.Enable(GL_BLEND);
    v->gl.BlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    v->gl.DrawArrays(GL_TRIANGLES, 0, h->verts);
}

void hud_gl_draw(GlView *v, int width, int height, const unsigned char *palette)
{
    const struct HudGl *h = v->hud;
    if (!h->verts) return;
    draw(v, (float[16]){2 * h->focal / width, 0, 0, 0,
                        0, 2 * h->focal / height, 0, 0,
                        0, 0, 0, 0,
                        0, 1 - 2 * h->top / height, 0, 1}, (float[3]){0}, palette);
    v->gl.Disable(GL_BLEND);
}

void hud_gl_draw_eye(GlView *v, const float matrix[16], const float glass[3],
                     const unsigned char *palette)
{
    if (v->hud->verts) draw(v, matrix, glass, palette);
}
