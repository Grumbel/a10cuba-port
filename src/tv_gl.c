/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

/* The small screen of the cockpit: what the camera of a Maverick sees, the
 * list of damages and the test. It is a picture for the panel. */

#include "cockpit_ink.h"
#include "gl_private.h"
#include "scene_frame.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* Of the picture, and pixels of the largest art, in which the pages are laid out. */
enum { SIZE = 768, ART = 234, STEPS = SCENE_HEAD - SCENE_TV, TEST_END = 120 };
typedef struct { float x, y, r, g, b; } TvVert;

struct TvGl {
    unsigned prog, vbo, fbo, texture, depth;
    uint32_t words[STEPS];
    float at[2], before[2];     /* left and top of the window, and a step ago */
    bool fresh;
    TvVert *data;
    int count, room;
};

static const char *TV_VS =
    "#version 330 core\n"
    "layout(location=0) in vec2 a_pos;\n"
    "layout(location=1) in vec3 a_colour;\n"
    "out vec3 colour;\n"
    "void main() {\n"
    "  colour = a_colour;\n"
    "  gl_Position = vec4(a_pos, 0.0, 1.0);\n"
    "}\n";

static const char *TV_FS =
    "#version 330 core\n"
    "in vec3 colour;\n"
    "out vec4 frag_color;\n"
    "void main() { frag_color = vec4(colour, 1.0); }\n";

static uint32_t word(const struct TvGl *t, int which)
{
    return t->words[which - SCENE_TV];
}

int tv_gl_open(GlView *v)
{
    struct TvGl *t = calloc(1, sizeof *t);
    if (!t) return -1;
    v->tv = t;
    if (gl_link(v, TV_VS, TV_FS, NULL, 0, &t->prog) != 0) return -1;
    v->gl.GenBuffers(1, &t->vbo);
    v->gl.GenTextures(1, &t->texture);
    v->gl.ActiveTexture(GL_TEXTURE0);
    v->gl.BindTexture(GL_TEXTURE_2D, t->texture);
    v->gl.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, SIZE, SIZE, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    v->gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    v->gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    v->gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    v->gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    v->gl.GenRenderbuffers(1, &t->depth);
    v->gl.BindRenderbuffer(GL_RENDERBUFFER, t->depth);
    v->gl.RenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, SIZE, SIZE);
    v->gl.GenFramebuffers(1, &t->fbo);
    v->gl.BindFramebuffer(GL_FRAMEBUFFER, t->fbo);
    v->gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t->texture, 0);
    v->gl.FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, t->depth);
    bool complete = v->gl.CheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    v->gl.BindFramebuffer(GL_FRAMEBUFFER, 0);
    if (!complete) SDL_SetError("no picture for the small screen");
    return complete ? gl_ok(v, "small screen setup") : -1;
}

void tv_gl_close(GlView *v)
{
    struct TvGl *t = v->tv;
    if (!t) return;
    if (t->fbo) v->gl.DeleteFramebuffers(1, &t->fbo);
    if (t->depth) v->gl.DeleteRenderbuffers(1, &t->depth);
    if (t->texture) v->gl.DeleteTextures(1, &t->texture);
    if (t->vbo) v->gl.DeleteBuffers(1, &t->vbo);
    if (t->prog) v->gl.DeleteProgram(t->prog);
    free(t->data);
    free(t);
    v->tv = NULL;
}

bool tv_gl_read(GlView *v, const uint32_t *head)
{
    struct TvGl *t = v->tv;
    const uint32_t *in = head + SCENE_TV, page = in[0];
    if ((page & 0xff) > SCENE_TV_TEST || (page >> 16) > 4) return false;
    if (page & SCENE_TV_CAMERA) {
        const uint32_t size = head[SCENE_TV_SIZE];
        if (!(size & 0xffff) || !(size >> 16) || !(head[SCENE_TV_FOCAL] & 0xffff)) return false;
        memcpy(t->before, t->at, sizeof t->before);
        t->at[0] = (int16_t)head[SCENE_TV_LEFT];
        t->at[1] = (int16_t)(head[SCENE_TV_LEFT] >> 16);
        /* It was off or the zoom was another. */
        if (page != t->words[0] || size != word(t, SCENE_TV_SIZE)) memcpy(t->before, t->at, sizeof t->before);
    }
    memcpy(t->words, in, sizeof t->words);
    t->fresh = true;
    return true;
}

/* ---- Lines, in pixels from the top left corner ------------------------------ */

static void put(struct TvGl *t, float x, float y, Vec3 c)
{
    if (t->count == t->room) {
        int room = t->room ? 2 * t->room : 1024;
        TvVert *data = realloc(t->data, (size_t)room * sizeof *data);
        if (!data) return;
        t->data = data;
        t->room = room;
    }
    t->data[t->count++] = (TvVert){x, y, c.x, c.y, c.z};
}

static void add_line(struct TvGl *t, float x0, float y0, float x1, float y1, float half, Vec3 c)
{
    float far = fmaxf(hypotf(x1 - x0, y1 - y0), 1e-3f), ex = (x1 - x0) / far * half, ey = (y1 - y0) / far * half;
    x0 -= ex, y0 -= ey, x1 += ex, y1 += ey;
    const float at[6][2] = {{x0 - ey, y0 + ex}, {x1 - ey, y1 + ex}, {x1 + ey, y1 - ex},
                            {x0 - ey, y0 + ex}, {x1 + ey, y1 - ex}, {x0 + ey, y0 - ex}};
    for (int i = 0; i < 6; ++i) put(t, at[i][0], at[i][1], c);
}

/* Four corners and a cross with a gap in the middle (FUN_100673e0). */
static void add_marks(struct TvGl *t, float x, float y, float w, float h, Vec3 c)
{
    for (int side = -1; side <= 1; side += 2) {
        const float s = (float)side;
        for (int k = -1; k <= 1; k += 2) {
            const float e = (float)k;
            add_line(t, x + s * w, y + e * h, x + s * w / 2, y + e * h, 0.7f, c);
            add_line(t, x + s * w, y + e * h, x + s * w, y + e * h / 2, 0.7f, c);
        }
        add_line(t, x + s * w / 4, y, x + s * w / 2, y, 0.7f, c);
        add_line(t, x, y + s * h / 4, x, y + s * h / 2, 0.7f, c);
    }
}

/* From a column of eight pixels. */
static void add_text(struct TvGl *t, const char *text, int column, int line, Vec3 c)
{
    const float y = 16 + 25 * (float)line;
    for (; *text; ++text, ++column) {
        const signed char *at = cockpit_glyph(*text);
        const float x = 63 + 8 * (float)column;
        for (; at && at[0] != 99 && at[2] != 99; at += 2)
            if (at[0] != 98 && at[2] != 98)
                add_line(t, x + 0.72f * at[0], y + 0.9f * at[1], x + 0.72f * at[2], y + 0.9f * at[3], 0.55f, c);
    }
}

static void draw_lines(GlView *v, float width, float height)
{
    struct TvGl *t = v->tv;
    for (int i = 0; i < t->count; ++i) {
        t->data[i].x = 2 * t->data[i].x / width - 1;
        t->data[i].y = 1 - 2 * t->data[i].y / height;
    }
    v->gl.UseProgram(t->prog);
    v->gl.BindBuffer(GL_ARRAY_BUFFER, t->vbo);
    v->gl.BufferData(GL_ARRAY_BUFFER, t->count * (ptrdiff_t)sizeof *t->data, t->data, GL_STREAM_DRAW);
    for (unsigned i = 0; i < 6; ++i)
        (i < 2 ? v->gl.EnableVertexAttribArray : v->gl.DisableVertexAttribArray)(i);
    v->gl.VertexAttribPointer(0, 2, GL_FLOAT, 0, sizeof(TvVert), (const void *)0);
    v->gl.VertexAttribPointer(1, 3, GL_FLOAT, 0, sizeof(TvVert), (const void *)offsetof(TvVert, r));
    if (t->count) v->gl.DrawArrays(GL_TRIANGLES, 0, t->count);
    t->count = 0;
}

/* ---- Pages ------------------------------------------------------------------ */

static const Vec3 GREEN = {0.098f, 0.600f, 0.165f}, WHITE = {1, 1, 1};

static void add_damage(struct TvGl *t)
{
    static const char *const PARTS[DAMAGE_KINDS] = {
        [DAMAGE_ENGINE_LEFT] = "Engine L", [DAMAGE_ENGINE_RIGHT] = "Engine R", [DAMAGE_SAS] = "SAS",
        [DAMAGE_CONTROL] = "Control", [DAMAGE_FUEL] = "Fuel", [DAMAGE_GUN] = "Gun",
        [DAMAGE_AIRFRAME] = "Airframe", [DAMAGE_HUD] = "Heads-Up", [DAMAGE_GEAR] = "Gear"};
    for (int i = 0; i < DAMAGE_KINDS; ++i) {
        add_text(t, PARTS[i], 0, i, GREEN);
        add_text(t, word(t, SCENE_TV_STATE) >> i & 1 ? "MALF" : "Okay", 10, i, GREEN);
    }
}

/* Marks of three sizes, then a line of letters every ten steps, as in
 * FUN_10067010. The step is the one that comes next. */
static void add_test(struct TvGl *t)
{
    static const char *const LINES[] = {"1234567890/%()", "ABCDEFGHIJKLM", "NOPQRSTUVWXYZ",
                                        "abcdefghijklm", "nopqrstuvwxyz"};
    int step = (int)word(t, SCENE_TV_STATE) - 1;
    if (step < 0 || step >= TEST_END) return;
    if (step < 30) {
        float half = ART / 8.0f * (float)(step / 10 + 1);
        add_marks(t, ART / 2.0f, ART / 2.0f, half, half, GREEN);
        return;
    }
    add_text(t, "CHARACTER", 2, 0, GREEN);
    add_text(t, "GENERATOR", 2, 1, GREEN);
    for (int i = 0; i < (int)SDL_arraysize(LINES) && step >= 40 + 10 * i; ++i) add_text(t, LINES[i], 0, 2 + i, GREEN);
}

static void draw_camera(GlView *v)
{
    struct TvGl *t = v->tv;
    const float w = (float)(word(t, SCENE_TV_SIZE) & 0xffff), h = (float)(word(t, SCENE_TV_SIZE) >> 16);
    const float zoom = (float)(1 << (word(t, SCENE_TV) >> 16));
    const float focal = (float)(word(t, SCENE_TV_FOCAL) & 0xffff) * zoom, time = scene_gl_part(v);
    const float left = t->before[0] + time * (t->at[0] - t->before[0]);
    const float top = t->before[1] + time * (t->at[1] - t->before[1]);
    const GlEye eye = {.axes = {1, 0, 0, 0, 1, 0, 0, 0, 1}, .left = left / focal, .right = (left + w) / focal,
                       .up = top / focal, .down = (top - h) / focal};
    scene_gl_draw_tv(v, &eye, (float)SIZE / w);
    /* The first is what the missile can see, the others how far it has turned. */
    const uint32_t slew = word(t, SCENE_TV_SLEW);
    const float x = w * (0.5f + 0.75f * (int16_t)slew / 4096), y = h * (0.5f - 0.75f * (int16_t)(slew >> 16) / 4096);
    add_marks(t, w / 2, h / 2, w * zoom / 10, h * zoom / 10, WHITE);
    add_line(t, 0.5f, y, 7.5f, y, 0.7f, WHITE);
    add_line(t, x, 0.5f, x, 7.5f, 0.7f, WHITE);
    draw_lines(v, w, h);
}

void tv_gl_update(GlView *v)
{
    struct TvGl *t = v->tv;
    const uint32_t page = word(t, SCENE_TV);
    if (!t->fresh && !(page & SCENE_TV_CAMERA)) return;
    t->fresh = false;
    v->gl.Disable(GL_BLEND);
    v->gl.Disable(GL_DEPTH_TEST);
    v->gl.BindFramebuffer(GL_FRAMEBUFFER, t->fbo);
    v->gl.Viewport(0, 0, SIZE, SIZE);
    v->gl.ClearColor(0.098f, 0.098f + 0.067f * cockpit_gl_day(v), 0.098f, 1);
    v->gl.Clear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    if (page & SCENE_TV_CAMERA) {
        draw_camera(v);
    } else {
        if ((page & 0xff) == SCENE_TV_DAMAGE) add_damage(t);
        if ((page & 0xff) == SCENE_TV_TEST) add_test(t);
        draw_lines(v, ART, ART);
    }
    v->gl.Disable(GL_DEPTH_TEST);
    v->gl.BindFramebuffer(GL_FRAMEBUFFER, 0);
    v->gl.ActiveTexture(GL_TEXTURE0);
    v->gl.BindTexture(GL_TEXTURE_2D, t->texture);
    v->gl.GenerateMipmap(GL_TEXTURE_2D);
}

unsigned tv_gl_texture(const GlView *v)
{
    return v->tv->texture;
}

bool tv_gl_place(const GlView *v, float place[4], float *corner)
{
    const struct TvGl *t = v->tv;
    if (!(word(t, SCENE_TV) & SCENE_TV_CAMERA)) return false;
    place[0] = (int16_t)word(t, SCENE_TV_PLACE);
    place[1] = (float)(word(t, SCENE_TV_PLACE) >> 16);
    place[2] = (float)(word(t, SCENE_TV_SIZE) & 0xffff);
    place[3] = (float)(word(t, SCENE_TV_SIZE) >> 16);
    *corner = (float)(word(t, SCENE_TV_FOCAL) >> 16);
    return *corner < place[2] / 2 && *corner < place[3] / 2;
}
