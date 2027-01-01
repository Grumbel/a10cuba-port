/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

/* A cockpit in 3D for the headset, in metres from the pilot's eye: right, up,
 * forward. Scales and lettering of the panel are from cockpit_ink.c, all else is
 * made here. */

#include "cockpit_ink.h"
#include "gl_private.h"
#include "vr_protocol.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    Vec3 at, normal;
    float u, v;                 /* in the art, for the ink on it, or u < 0 */
    Vec3 colour;                /* 2 more than its own; without that u and v are in the picture of the screen */
} Vert;

typedef struct {
    Vert *data;
    int count, limit;
    bool full;
} Verts;

/* What the pilot moves. */
enum { PART_THROTTLES, PART_PEDALS = PART_THROTTLES + 2, PART_STICK = PART_PEDALS + 2, PARTS_HELD };

struct CockpitGl {
    unsigned prog, shape_vbo, panel_vbo, ink;
    int u_matrix, u_part, u_eye, u_sun, u_gain, u_shift, u_alpha, u_ink, u_rows, u_lift;
    int back_verts;             /* of the shape, the last ones */
    int part_verts[PARTS_HELD + 1];             /* where what moves begins, behind the shape */
    int shape_verts, panel_verts, glass_verts;
    int width, height, top, focal;
    float lean;
    bool window;                /* whose panel it is */
    bool glass;                 /* before the HUD */
    /* Needles go on turning until the next step of the game. */
    unsigned needle_vbo;
    int needle_count;
    struct vr_needle needles[VR_NEEDLES];
    float from[VR_NEEDLES], by[VR_NEEDLES];     /* angles */
    uint64_t turned;            /* when they came, in ns */
    Vec3 needle_colour;
    short switches[VR_SWITCHES];
    float moved_from[VR_SWITCHES];              /* positions */
    uint64_t moved[VR_SWITCHES];                /* when that changed, in ns */
    /* The horizon turns as the needles do. Radians. */
    bool horizon;
    float pitch, roll, pitch_by, roll_by, heading, heading_by;
    float slip, slip_by;        /* -1 to 1, to the right */
    Vec3 sky, ground;
    /* Lamps, buttons and labels: made again when one of them changes. */
    unsigned lamp_vbo;
    int lamp_verts;
    struct vr_lamps lamps;
    bool with_lamps;
    /* The radar warnings turn, too. */
    struct vr_contact contacts[VR_CONTACTS];
    float contact_from[VR_CONTACTS][2], contact_by[VR_CONTACTS][2];     /* angle, how far of the way to the edge */
    Vec3 contact_colour[2];
    bool counted;
    float drums[VR_DRUMS], drums_by[VR_DRUMS];
    float held[VR_CONTROLS], held_by[VR_CONTROLS];      /* -1 to 1 */
};

static const char *COCKPIT_VS =
    "#version 330 core\n"
    "layout(location=0) in vec3 a_pos;\n"
    "layout(location=1) in vec3 a_normal;\n"
    "layout(location=2) in vec2 a_uv;\n"
    "layout(location=3) in vec3 a_colour;\n"
    "uniform mat4 matrix, part;\n"
    "out vec3 pos, normal, colour;\n"
    "out vec2 uv;\n"
    "void main() {\n"
    "  pos = (part * vec4(a_pos, 1.0)).xyz;\n"
    "  normal = mat3(part) * a_normal;\n"
    "  uv = a_uv;\n"
    "  colour = a_colour;\n"
    "  gl_Position = matrix * vec4(pos, 1.0);\n"
    "}\n";

/* The small screen has a picture of its own (tv_gl.c). */
static const char *COCKPIT_FS =
    "#version 330 core\n"
    "in vec3 pos, normal, colour;\n"
    "in vec2 uv;\n"
    "uniform sampler2D panel, marks;\n"
    "uniform vec3 eye, sun, gain, shift;\n"
    "uniform vec3 ink;\n"
    "const float dark = 0.098;\n"            /* as DARKEST */
    "uniform float alpha, rows, lift;\n"       /* from the picture to the marks */
    "out vec4 frag_color;\n"
    "void main() {\n"
    "  vec3 n = normalize(normal);\n"
    "  if (dot(n, eye - pos) < 0.0) n = -n;\n"
    "  float lit = max(dot(n, sun), 0.0);\n"
    "  vec3 c;\n"
    "  if (uv.x < -1.5) c = colour * (0.95 + 0.2 * lit);\n"
    "  else if (uv.x >= 0.0) {\n"
    "    float mark = texture(marks, vec2(uv.x, uv.y * rows - lift), -0.5).r;\n"
    /* 2 more: a colour of its own, in the light of the game. */
    "    if (colour.r > 1.5) {\n"
    "      float shine = 0.05 * pow(max(dot(n, normalize(sun + normalize(eye - pos))), 0.0), 12.0);\n"
    "      vec3 own = dark + (colour - 2.0 + shine - dark) * (ink - dark) / (1.0 - dark);\n"
    "      c = mix(own, ink, mark) * (0.94 + 0.12 * lit);\n"
    "    }\n"
    "    else c = texture(panel, uv).rgb * (0.96 + 0.1 * lit);\n"
    "  }\n"
    "  else {\n"
    "    vec3 to_eye = normalize(eye - pos);\n"
    "    float shine = 0.10 * pow(max(dot(n, normalize(sun + to_eye)), 0.0), 20.0);\n"
    "    float edge = 0.05 * pow(1.0 - max(dot(n, to_eye), 0.0), 3.0) * (0.6 + 0.4 * n.y);\n"
    "    c = (colour * (0.62 + 0.16 * n.y - 0.08 * n.z + 0.5 * lit) + shine + edge) * gain + shift;\n"
    "  }\n"
    "  frag_color = vec4(c * alpha, alpha);\n"
    "}\n";

/* ---- Shapes ---------------------------------------------------------------- */

static Vec3 vec(float x, float y, float z)
{
    return (Vec3){x, y, z};
}

static Vec3 plus(Vec3 a, Vec3 b, float times)
{
    return vec(a.x + b.x * times, a.y + b.y * times, a.z + b.z * times);
}

static Vec3 cross(Vec3 a, Vec3 b)
{
    return vec(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
}

static Vec3 unit(Vec3 a)
{
    float length = sqrtf(a.x * a.x + a.y * a.y + a.z * a.z);
    return length > 1e-9f ? vec(a.x / length, a.y / length, a.z / length) : vec(0, 1, 0);
}

static Vec3 grey(float level)
{
    return vec(level, level, level);
}

/* The game's palette goes from this to white, which gets darker at night. */
#define DARKEST 0.098f

/* DAY: how bright white is. */
static Vec3 by_day(Vec3 colour, float day)
{
    const float gain = (day - DARKEST) / (1 - DARKEST);
    return plus(grey(DARKEST * (1 - gain)), colour, gain);
}

static void put(Verts *to, Vert p)
{
    if (to->count == to->limit) {
        int limit = to->limit ? 2 * to->limit : 8192;
        Vert *data = realloc(to->data, (size_t)limit * sizeof *data);
        if (!data) {
            to->full = true;
            return;
        }
        to->data = data;
        to->limit = limit;
    }
    to->data[to->count++] = p;
}

static void put_quad(Verts *to, Vert a, Vert b, Vert c, Vert d)
{
    put(to, a), put(to, b), put(to, c);
    put(to, a), put(to, c), put(to, d);
}

/* The normal can point to either side. */
static void flat(Verts *to, Vec3 a, Vec3 b, Vec3 c, Vec3 d, Vec3 colour)
{
    Vec3 n = unit(cross(plus(c, a, -1), plus(d, b, -1)));
    Vert v = {.normal = n, .u = -1, .colour = colour}, p[4] = {v, v, v, v};
    p[0].at = a, p[1].at = b, p[2].at = c, p[3].at = d;
    put_quad(to, p[0], p[1], p[2], p[3]);
}

/* A block between two rectangles, each with four corners in turn. */
static void block(Verts *to, const Vec3 a[4], const Vec3 b[4], Vec3 colour)
{
    for (int i = 0; i < 4; ++i) flat(to, a[i], a[(i+1) & 3], b[(i+1) & 3], b[i], colour);
    flat(to, a[0], a[1], a[2], a[3], colour);
    flat(to, b[0], b[1], b[2], b[3], colour);
}

static void box(Verts *to, float x0, float y0, float z0, float x1, float y1, float z1, Vec3 colour)
{
    const Vec3 a[4] = {{x0,y0,z0}, {x1,y0,z0}, {x1,y1,z0}, {x0,y1,z0}};
    const Vec3 b[4] = {{x0,y0,z1}, {x1,y0,z1}, {x1,y1,z1}, {x0,y1,z1}};
    block(to, a, b, colour);
}

/* Around the way from A to B, with a lid at B. */
static void cone(Verts *to, Vec3 a, Vec3 b, float ra, float rb, int sides, Vec3 colour)
{
    Vec3 along = unit(plus(b, a, -1));
    Vec3 right = unit(cross(fabsf(along.y) < 0.9f ? vec(0, 1, 0) : vec(1, 0, 0), along));
    Vec3 up = cross(along, right);
    Vert last = {0}, top = {b, along, -1, 0, colour};
    for (int i = 0; i <= sides; ++i) {
        float t = 2 * SDL_PI_F * (float)i / (float)sides;
        Vec3 out = plus(plus(vec(0, 0, 0), right, cosf(t)), up, sinf(t));
        Vert low = {plus(a, out, ra), out, -1, 0, colour}, high = low;
        high.at = plus(b, out, rb);
        if (i) {
            Vert before = last, lid = high, lid_before;
            before.at = plus(b, last.normal, rb);
            put_quad(to, last, low, high, before);
            lid_before = before;
            lid.normal = lid_before.normal = along;
            put(to, top), put(to, lid_before), put(to, lid);
        }
        last = low;
    }
}

/* Four corners in turn, the last two in the colour LOW. */
static void shade(Verts *to, Vec3 a, Vec3 b, Vec3 c, Vec3 d, Vec3 high, Vec3 low)
{
    int first = to->count;
    flat(to, a, b, c, d, high);
    if (to->full) return;
    to->data[first + 2].colour = to->data[first + 4].colour = to->data[first + 5].colour = low;
}

/* Around a rectangle with round corners. */
enum { ROUND = 3, AROUND = 4 * (ROUND + 1) };

static void corner(int i, float wide, float high, float r, float at[2], float normal[2])
{
    int k = i / (ROUND + 1) % 4;
    float t = ((float)k + (float)(i % (ROUND + 1)) / ROUND) * SDL_PI_F / 2;
    normal[0] = cosf(t), normal[1] = sinf(t);
    at[0] = (k == 0 || k == 3 ? 1.0f : -1.0f) * (wide - r) + r * normal[0];
    at[1] = (k < 2 ? 1.0f : -1.0f) * (high - r) + r * normal[1];
}

static void lid(Verts *to, const Vert ring[AROUND], Vec3 normal)
{
    for (int i = 1; i < AROUND - 1; ++i) {
        Vert v[3] = {ring[0], ring[i], ring[i + 1]};
        for (int k = 0; k < 3; ++k) v[k].normal = normal, put(to, v[k]);
    }
}

/* A place on the way of a bar. WIDE and HIGH are half of its size there, UP is
 * where its height goes. */
typedef struct { Vec3 at, up; float wide, high; } Knot;

static void bar(Verts *to, const Knot *knots, int count, float round, Vec3 colour)
{
    Vert last[AROUND];
    for (int i = 0; i < count; ++i) {
        const Knot *k = &knots[i];
        Vec3 along = unit(plus(knots[i < count - 1 ? i + 1 : i].at, knots[i ? i - 1 : i].at, -1));
        Vec3 side = unit(cross(along, k->up)), up = cross(side, along);
        Vert now[AROUND];
        for (int j = 0; j < AROUND; ++j) {
            float at[2], n[2];
            corner(j, k->wide, k->high, fminf(round, fminf(k->wide, k->high)), at, n);
            now[j] = (Vert){plus(plus(k->at, side, at[0]), up, at[1]),
                            plus(plus(vec(0, 0, 0), side, n[0]), up, n[1]), -1, 0, colour};
        }
        for (int j = 0; i && j < AROUND; ++j) {
            int next = (j + 1) % AROUND;
            put_quad(to, last[j], last[next], now[next], now[j]);
        }
        if (i == 0) lid(to, now, plus(vec(0, 0, 0), along, -1));
        if (i == count - 1) lid(to, now, along);
        memcpy(last, now, sizeof last);
    }
}

/* A box with round edges. */
static void soft_box(Verts *to, float x0, float y0, float z0, float x1, float y1, float z1, float r,
                     Vec3 colour)
{
    float wide = fabsf(x1 - x0) / 2, high = fabsf(y1 - y0) / 2, deep = fabsf(z1 - z0) / 2;
    Vec3 middle = {(x0 + x1) / 2, (y0 + y1) / 2, (z0 + z1) / 2};
    Vert last[AROUND];
    r = fminf(r, fminf(wide, fminf(high, deep)));
    for (int i = 0; i < 2 * (ROUND + 1); ++i) {
        bool front = i > ROUND;
        float t = ((float)(i % (ROUND + 1)) / ROUND - (front ? 0 : 1)) * SDL_PI_F / 2;
        float less = r * (1 - cosf(t)), z = (front ? 1.0f : -1.0f) * (deep - r) + r * sinf(t);
        Vert now[AROUND];
        for (int j = 0; j < AROUND; ++j) {
            float at[2], n[2];
            corner(j, wide - less, high - less, r - less, at, n);
            now[j] = (Vert){plus(middle, vec(at[0], at[1], z), 1),
                            vec(n[0] * cosf(t), n[1] * cosf(t), sinf(t)), -1, 0, colour};
        }
        for (int j = 0; i && j < AROUND; ++j) {
            int next = (j + 1) % AROUND;
            put_quad(to, last[j], last[next], now[next], now[j]);
        }
        if (i == 0) lid(to, now, vec(0, 0, -1));
        if (i == 2 * ROUND + 1) lid(to, now, vec(0, 0, 1));
        memcpy(last, now, sizeof last);
    }
}

/* Turned on a lathe: how far along the axis, and the radius there. Edges of
 * more than 40 degrees stay sharp. */
static void turned_shape(Verts *to, Vec3 from, Vec3 axis, const float (*shape)[2], int count, int sides,
                         Vec3 colour)
{
    float n[32][2];
    axis = unit(axis);
    Vec3 right = unit(cross(fabsf(axis.y) < 0.9f ? vec(0, 1, 0) : vec(1, 0, 0), axis));
    Vec3 up = cross(axis, right);
    count = SDL_min(count, 32);
    for (int i = 0; i < count - 1; ++i) {
        float along = shape[i + 1][0] - shape[i][0], out = shape[i + 1][1] - shape[i][1];
        float far = fmaxf(hypotf(along, out), 1e-9f);
        n[i][0] = -out / far, n[i][1] = along / far;
    }
    for (int i = 0; i < count - 1; ++i) {
        float end[2][2];
        for (int e = 0; e < 2; ++e) {
            int k = SDL_clamp(i + (e ? 1 : -1), 0, count - 2);
            bool smooth = n[i][0] * n[k][0] + n[i][1] * n[k][1] > 0.766f;
            for (int d = 0; d < 2; ++d) end[e][d] = n[i][d] + (smooth ? n[k][d] : 0);
        }
        Vert last[2];
        for (int j = 0; j <= sides; ++j) {
            float t = 2 * SDL_PI_F * (float)j / (float)sides;
            Vec3 out = plus(plus(vec(0, 0, 0), right, cosf(t)), up, sinf(t));
            Vert now[2];
            for (int e = 0; e < 2; ++e)
                now[e] = (Vert){plus(plus(from, axis, shape[i + e][0]), out, shape[i + e][1]),
                                unit(plus(plus(vec(0, 0, 0), axis, end[e][0]), out, end[e][1])), -1, 0, colour};
            if (j) put_quad(to, last[0], now[0], now[1], last[1]);
            memcpy(last, now, sizeof last);
        }
    }
}

static void bolt(Verts *to, Vec3 at, Vec3 out, float r, Vec3 colour)
{
    const float shape[][2] = {{-0.002f, r}, {r * 0.25f, r}, {r * 0.5f, r * 0.75f}, {r * 0.55f, 0}};
    turned_shape(to, at, out, shape, 4, 8, colour);
}

/* STEPS places from each point to the next, on a smooth line. */
static Vec3 on_curve(const Vec3 *p, int count, int steps, int i)
{
    int k = SDL_min(i / steps, count - 2);
    float t = (float)(i - k * steps) / (float)steps, t2 = t * t, t3 = t2 * t;
    const float w[4] = {(-t3 + 2 * t2 - t) / 2, (3 * t3 - 5 * t2 + 2) / 2, (-3 * t3 + 4 * t2 + t) / 2,
                        (t3 - t2) / 2};
    Vec3 at = {0, 0, 0};
    for (int j = 0; j < 4; ++j) at = plus(at, p[SDL_clamp(k + j - 1, 0, count - 1)], w[j]);
    return at;
}

/* A round tube on a smooth line. */
static void tube(Verts *to, const Vec3 *p, int count, float r, Vec3 colour)
{
    enum { STEPS = 6 };
    Knot knots[64];
    int all = SDL_min((count - 1) * STEPS + 1, 64);
    for (int i = 0; i < all; ++i) knots[i] = (Knot){on_curve(p, count, STEPS, i), {0.02f, 1, 0.03f}, r, r};
    bar(to, knots, all, r, colour);
}

/* ---- The cockpit without instruments --------------------------------------- */

static const Vec3 FRAME = {0.25f, 0.21f, 0.185f}, DARK = {0.13f, 0.13f, 0.135f},
                  SEAL = {0.055f, 0.055f, 0.058f}, BOLT = {0.33f, 0.29f, 0.26f};
static const float SILL = -0.27f, HALF = 0.42f, CONSOLE = -0.50f, INNER = 0.25f, END = 0.57f,
                   FLOOR = -1.02f;

/* The windscreen's bow and the arch behind the seat. */
static Vec3 arch(float angle, float z, float lean, float high)
{
    return vec(HALF * cosf(angle), SILL + high * sinf(angle), z - lean * sinf(angle));
}

static Vec3 arch_out(float angle, float high)
{
    return unit(vec(cosf(angle) / HALF, sinf(angle) / high, 0));
}

/* A hoop of the frame. OUT is how far its middle is from the arch. */
static void add_arch(Verts *to, float z, float lean, float high, float out, float wide, float thick,
                     float round, Vec3 colour)
{
    enum { PARTS = 72 };
    Knot knots[PARTS + 1];
    for (int i = 0; i <= PARTS; ++i) {
        float a = -0.04f + (SDL_PI_F + 0.08f) * (float)i / PARTS;
        Vec3 up = arch_out(a, high);
        knots[i] = (Knot){plus(arch(a, z, lean, high), up, out), up, wide, thick};
    }
    bar(to, knots, PARTS + 1, round, colour);
}

/* The frame of the canopy, or of the glass in front of it, with its bolts. */
static void add_hoop(Verts *to, float z, float lean, float high, float wide)
{
    add_arch(to, z, lean, high, 0.013f, wide, 0.013f, 0.007f, FRAME);
    for (int i = 0; i < 21; ++i) {
        float a = SDL_PI_F * (0.045f + 0.91f * (float)i / 20);
        Vec3 out = arch_out(a, high);
        bolt(to, arch(a, z, lean, high), plus(vec(0, 0, 0), out, -1), 0.0036f, BOLT);
    }
}

static const Vec3 RAIL[] = {{0.42f, -0.27f, -0.92f}, {0.42f, -0.27f, -0.42f}, {0.42f, -0.27f, 0.08f},
                            {0.419f, -0.27f, 0.55f}, {0.388f, -0.264f, 0.97f}, {0.225f, -0.22f, 1.45f}};

/* Along the edge of the cockpit, moved by IN and DOWN. */
static void add_side_rail(Verts *to, float side, float in, float down, float wide, float high, float round,
                          Vec3 colour)
{
    enum { STEPS = 8, COUNT = 5 * STEPS + 1 };
    Knot knots[COUNT];
    for (int i = 0; i < COUNT; ++i) {
        Vec3 at = on_curve(RAIL, 6, STEPS, i);
        knots[i] = (Knot){{side * (at.x - in), at.y - down, at.z}, {0, 1, 0}, wide, high};
    }
    bar(to, knots, COUNT, round, colour);
}

static void add_canopy(Verts *to)
{
    enum { POST = 24 };
    const float BOW = 0.62f, LEAN_BACK = 0.20f, HIGH = 0.60f;
    /* The canopy closes behind the bow of the windscreen, with a seal between
     * them. */
    add_hoop(to, BOW, LEAN_BACK, HIGH, 0.017f);
    add_arch(to, BOW - 0.021f, LEAN_BACK, HIGH, 0.018f, 0.008f, 0.013f, 0.003f, SEAL);
    add_hoop(to, BOW - 0.042f, LEAN_BACK, HIGH, 0.014f);
    add_arch(to, BOW + 0.006f, LEAN_BACK, HIGH, 0.036f, 0.026f, 0.006f, 0.003f, SEAL);
    add_hoop(to, -0.85f, -0.10f, 0.62f, 0.036f);
    add_arch(to, -0.81f, -0.10f, 0.62f, 0.022f, 0.008f, 0.013f, 0.003f, SEAL);
    for (int s = -1; s <= 1; s += 2) {
        float x = (float)s;
        /* Posts of the flat pane in front. They grow wider where they meet
         * the bow and the nose. */
        const Vec3 high = {x*0.1685f, 0.306f, 0.405f}, low = {x*0.215f, -0.225f, 1.43f};
        const Vec3 up = unit(vec(x*0.35f, 1, 0.45f));
        Knot post[POST + 1], seal[POST + 1];
        for (int i = 0; i <= POST; ++i) {
            float t = (float)i / POST, near = expf(-t * 11) + 0.7f * expf(-(1 - t) * 9);
            Vec3 at = plus(plus(vec(0, 0, 0), high, 1 - t), low, t);
            post[i] = (Knot){at, up, 0.0125f + 0.013f * near, 0.015f};
            seal[i] = (Knot){plus(plus(at, up, 0.012f), plus(low, high, -1), 0.045f * (1 - t)), up,
                             0.0170f + 0.012f * near, 0.005f};
        }
        bar(to, post, POST + 1, 0.007f, FRAME);
        bar(to, seal, POST + 1, 0.003f, SEAL);
        for (int i = 1; i < 9; ++i) {
            float t = (float)i / 9;
            Vec3 side = unit(cross(plus(low, high, -1), up)), down = unit(cross(plus(low, high, -1), side));
            if (down.y > 0) down = plus(vec(0, 0, 0), down, -1);
            bolt(to, plus(plus(plus(vec(0, 0, 0), high, 1 - t), low, t), down, 0.0158f), down, 0.0032f, BOLT);
        }
        /* The rail of the canopy, its seal, and the sill with the hooks. */
        add_side_rail(to, x, 0, 0, 0.025f, 0.017f, 0.009f, FRAME);
        add_side_rail(to, x, -0.003f, 0.021f, 0.021f, 0.006f, 0.003f, SEAL);
        add_side_rail(to, x, -0.004f, 0.036f, 0.030f, 0.011f, 0.007f, grey(0.30f));
        for (int i = 0; i < 4; ++i) {
            float z = -0.62f + 0.33f * (float)i;
            soft_box(to, x*0.386f, SILL - 0.052f, z - 0.021f, x*0.41f, SILL - 0.022f, z + 0.021f, 0.004f, grey(0.36f));
            soft_box(to, x*0.383f, SILL - 0.040f, z - 0.008f, x*0.40f, SILL - 0.004f, z + 0.008f, 0.003f, grey(0.48f));
        }
        for (int i = 0; i < 14; ++i)
            bolt(to, vec(x*0.395f, SILL, -0.72f + 0.095f * (float)i), vec(-x, 0, 0), 0.0032f, BOLT);
        /* Feet of the bow. */
        soft_box(to, x*0.394f, SILL - 0.012f, BOW - 0.075f, x*0.446f, SILL + 0.030f, BOW + 0.030f, 0.009f, FRAME);
        for (int k = 0; k < 2; ++k)
            bolt(to, vec(x*0.394f, SILL + 0.013f, BOW - 0.055f + 0.065f * (float)k), vec(-x, 0, 0), 0.005f, BOLT);
        /* Handles on the bow. */
        Vec3 grip[7];
        for (int i = 0; i < 7; ++i) {
            static const float in[7] = {-0.004f, 0.016f, 0.023f, 0.024f, 0.023f, 0.016f, -0.004f};
            float a = 0.17f + 0.045f * (float)i;
            Vec3 at = plus(arch(a, BOW - 0.042f, LEAN_BACK, HIGH), arch_out(a, HIGH), -in[i]);
            grip[i] = vec(at.x * x, at.y, at.z);
        }
        tube(to, grip, 7, 0.0065f, DARK);
        /* Walls, darker to the floor. */
        shade(to, vec(x*0.425f, SILL - 0.04f, -0.88f), vec(x*0.425f, SILL - 0.04f, 0.95f),
              vec(x*0.44f, CONSOLE - 0.02f, 0.95f), vec(x*0.44f, CONSOLE - 0.02f, -0.88f),
              grey(0.28f), grey(0.19f));
        shade(to, vec(x*0.44f, CONSOLE, 0.40f), vec(x*0.44f, CONSOLE, 0.95f),
              vec(x*0.44f, FLOOR, 0.95f), vec(x*0.44f, FLOOR, 0.40f), grey(0.19f), grey(0.10f));
        shade(to, vec(x*0.425f, SILL - 0.02f, 0.93f), vec(x*0.225f, -0.23f, 1.44f),
              vec(x*0.225f, FLOOR, 1.44f), vec(x*0.44f, FLOOR, 0.95f), grey(0.16f), grey(0.09f));
        for (int i = 0; i < 5; ++i) {
            float z = -0.60f + 0.30f * (float)i;
            soft_box(to, x*0.416f, CONSOLE - 0.01f, z - 0.011f, x*0.45f, SILL - 0.035f, z + 0.011f, 0.004f, grey(0.30f));
            for (int k = 0; k < 2; ++k)
                bolt(to, vec(x*0.416f, CONSOLE + 0.03f + 0.13f * (float)k, z), vec(-x, 0, 0), 0.003f, grey(0.42f));
            /* Clamps of the cables. */
            soft_box(to, x*0.396f, -0.376f, z - 0.006f, x*0.420f, -0.332f, z + 0.006f, 0.004f, grey(0.38f));
        }
        /* Cables sag between the clamps. */
        for (int k = 0; k < 2; ++k) {
            Vec3 cable[10];
            for (int i = 0; i < 10; ++i)
                cable[i] = vec(x*0.407f, (k ? -0.364f : -0.345f) - (i & 1 ? 0 : 0.004f + 0.003f * (float)k),
                               -0.75f + 0.15f * (float)i);
            tube(to, cable, 10, k ? 0.006f : 0.0085f, grey(k ? 0.10f : 0.15f));
        }
    }
    /* The deck below the windscreen, and the lower frame of its flat pane. */
    flat(to, vec(-0.26f, -0.24f, 0.93f), vec(0.26f, -0.24f, 0.93f),
         vec(0.225f, -0.23f, 1.44f), vec(-0.225f, -0.23f, 1.44f), DARK);
    const Knot nose[2] = {{{-0.23f, -0.222f, 1.44f}, {0, 1, 0}, 0.018f, 0.014f},
                          {{0.23f, -0.222f, 1.44f}, {0, 1, 0}, 0.018f, 0.014f}};
    bar(to, nose, 2, 0.008f, FRAME);
}

static void knob(Verts *to, float x, float y, float z, float r)
{
    cone(to, vec(x, y, z), vec(x, y + 0.004f, z), r * 1.35f, r * 1.3f, 16, DARK);
    cone(to, vec(x, y + 0.004f, z), vec(x, y + 0.017f, z), r, r * 0.85f, 16, grey(0.80f));
    box(to, x - r * 0.12f, y + 0.017f, z, x + r * 0.12f, y + 0.0175f, z + r * 0.8f, grey(0.1f));
}

static void toggle(Verts *to, float x, float y, float z, bool on)
{
    cone(to, vec(x, y, z), vec(x, y + 0.005f, z), 0.007f, 0.0055f, 6, grey(0.55f));
    cone(to, vec(x, y + 0.004f, z), vec(x, y + 0.020f, z + (on ? 0.009f : -0.009f)),
         0.0022f, 0.0036f, 8, grey(0.78f));
}

/* Plates with what a console has on it. The game has no use for these. */
static void add_consoles(Verts *to)
{
    static const struct { signed char side; float z0, z1; char what[13]; } plates[] = {
        {-1, 0.435f, 0.56f, "kkttttttkkll"}, {-1, 0.02f, 0.115f, "tkktttttllll"},
        {-1, -0.10f, 0.01f, "kkkktttttttt"}, {-1, -0.24f, -0.11f, "kttktttttttt"},
        {1, 0.45f, 0.56f, "ttttttttllll"}, {1, 0.32f, 0.44f, "kkkktttttttt"},
        {1, 0.19f, 0.31f, "kttktllttttl"}, {1, 0.05f, 0.18f, "ttttkkkktttt"},
        {1, -0.09f, 0.04f, "kkkkkkkktttt"}, {1, -0.24f, -0.10f, "tttttttttttt"}};
    for (int s = -1; s <= 1; s += 2) {
        float x = (float)s;
        flat(to, vec(x*INNER, CONSOLE, -0.45f), vec(x*0.44f, CONSOLE, -0.45f),
             vec(x*0.44f, CONSOLE, END), vec(x*INNER, CONSOLE, END), grey(0.36f));
        shade(to, vec(x*INNER, CONSOLE, -0.45f), vec(x*INNER, CONSOLE, END),
              vec(x*INNER, FLOOR, END), vec(x*INNER, FLOOR, -0.45f), grey(0.25f), grey(0.12f));
        /* The end in front, below the panel. */
        shade(to, vec(x*INNER, CONSOLE, END), vec(x*0.44f, CONSOLE, END),
              vec(x*0.44f, FLOOR, END), vec(x*INNER, FLOOR, END), grey(0.20f), grey(0.10f));
        const Knot edge[5] = {{{x*INNER, CONSOLE, -0.45f}, {0, 1, 0}, 0.007f, 0.006f},
                              {{x*INNER, CONSOLE, END - 0.012f}, {0, 1, 0}, 0.007f, 0.006f},
                              {{x*(INNER + 0.004f), CONSOLE, END - 0.003f}, {0, 1, 0}, 0.007f, 0.006f},
                              {{x*(INNER + 0.013f), CONSOLE, END}, {0, 1, 0}, 0.007f, 0.006f},
                              {{x*0.44f, CONSOLE, END}, {0, 1, 0}, 0.007f, 0.006f}};
        bar(to, edge, 5, 0.005f, grey(0.42f));
    }
    for (size_t i = 0; i < SDL_arraysize(plates); ++i) {
        float x0 = 0.268f, x1 = 0.418f, side = plates[i].side;
        float z0 = plates[i].z0, z1 = plates[i].z1, top = CONSOLE + 0.006f;
        soft_box(to, side * x0, CONSOLE - 0.002f, z0, side * x1, top, z1, 0.0025f, grey(0.23f));
        for (int k = 0; k < 4; ++k)
            bolt(to, vec(side * (k & 1 ? x0 + 0.007f : x1 - 0.007f), top, k & 2 ? z0 + 0.007f : z1 - 0.007f),
                 vec(0, 1, 0), 0.0035f, grey(0.5f));
        for (int k = 0; k < 12; ++k) {
            float x = side * (x0 + (x1 - x0) * (0.16f + 0.227f * (float)(k % 4)));
            float z = z1 - (z1 - z0) * (0.2f + 0.3f * (float)(k / 4));
            if (plates[i].what[k] == 'k') knob(to, x, top, z, 0.0085f);
            else if (plates[i].what[k] == 't') toggle(to, x, top, z, (k * 7 + (int)i) % 3 != 0);
            else soft_box(to, x - 0.011f, top - 0.001f, z - 0.007f, x + 0.011f, top + 0.004f, z + 0.007f, 0.0015f,
                          (k + i) % 3 ? grey(0.12f) : vec(0.32f, 0.10f, 0.09f));
        }
    }
    /* Throttles. */
    soft_box(to, -0.418f, CONSOLE - 0.01f, 0.13f, -0.268f, CONSOLE + 0.03f, 0.42f, 0.008f, grey(0.20f));
    for (int k = 0; k < 2; ++k) {
        float x = -0.325f - 0.034f * (float)k;
        box(to, x - 0.004f, CONSOLE + 0.03f, 0.15f, x + 0.004f, CONSOLE + 0.031f, 0.40f, grey(0.05f));
    }
}

static const Vec3 SEAT = {0.22f, 0.23f, 0.19f};

static void add_stick_and_seat(Verts *to)
{
    flat(to, vec(-0.44f, FLOOR, -0.9f), vec(0.44f, FLOOR, -0.9f), vec(0.44f, FLOOR, 1.44f),
         vec(-0.44f, FLOOR, 1.44f), grey(0.17f));
    flat(to, vec(-0.45f, FLOOR, 1.42f), vec(0.45f, FLOOR, 1.42f), vec(0.45f, -0.32f, 1.42f),
         vec(-0.45f, -0.32f, 1.42f), grey(0.09f));
    flat(to, vec(-0.225f, -0.32f, 1.42f), vec(0.225f, -0.32f, 1.42f), vec(0.225f, -0.23f, 1.42f),
         vec(-0.225f, -0.23f, 1.42f), grey(0.09f));
    for (int s = -1; s <= 1; s += 2)
        flat(to, vec((float)s * 0.45f, FLOOR, 0.68f), vec((float)s * 0.45f, FLOOR, 1.44f),
             vec((float)s * 0.45f, -0.32f, 1.44f), vec((float)s * 0.45f, -0.32f, 0.68f), grey(0.13f));
    /* Behind the seat. */
    soft_box(to, -0.44f, FLOOR, -0.87f, 0.44f, SILL - 0.05f, -0.46f, 0.02f, grey(0.20f));
    for (int s = -1; s <= 1; s += 2) {
        float x = (float)s;
        /* Sides of the seat with their handles. */
        soft_box(to, x*0.205f, -0.82f, -0.34f, x*0.235f, -0.585f, 0.16f, 0.010f, grey(0.24f));
        const Vec3 handle[4] = {{x*0.22f, -0.60f, 0.085f}, {x*0.22f, -0.565f, 0.105f},
                                {x*0.22f, -0.545f, 0.135f}, {x*0.22f, -0.585f, 0.150f}};
        tube(to, handle, 4, 0.007f, vec(0.75f, 0.62f, 0.08f));
        /* Belts over the edge of the cushion. */
        const Knot belt[5] = {{{x*0.19f, -0.66f, -0.22f}, {0, 1, 0}, 0.021f, 0.003f},
                              {{x*0.165f, -0.652f, -0.12f}, {0, 1, 0}, 0.021f, 0.003f},
                              {{x*0.13f, -0.644f, -0.02f}, {0, 1, 0}, 0.021f, 0.003f},
                              {{x*0.10f, -0.646f, 0.06f}, {0, 1, 0}, 0.021f, 0.003f},
                              {{x*0.09f, -0.656f, 0.10f}, {0, 1, 0}, 0.021f, 0.003f}};
        bar(to, belt, 5, 0.002f, grey(0.30f));
        soft_box(to, x*0.065f, -0.66f, 0.085f, x*0.115f, -0.642f, 0.125f, 0.004f, grey(0.50f));
    }
    /* The cushion has a seam in the middle. */
    soft_box(to, -0.205f, -0.78f, -0.30f, -0.001f, -0.65f, 0.17f, 0.022f, SEAT);
    soft_box(to, 0.001f, -0.78f, -0.30f, 0.205f, -0.65f, 0.17f, 0.022f, SEAT);
    soft_box(to, -0.20f, -0.79f, -0.30f, 0.20f, -0.675f, 0.155f, 0.02f, plus(vec(0, 0, 0), SEAT, 0.7f));
}

/* Turned to the left and back, in radians. */
static Vec3 lean(Vec3 a, float side, float back)
{
    float c = cosf(back), s = sinf(back);
    a = vec(a.x, a.y * c + a.z * s, a.z * c - a.y * s);
    c = cosf(side), s = sinf(side);
    return vec(a.x * c - a.y * s, a.y * c + a.x * s, a.z);
}

static const Vec3 PIVOT = {0, -1.00f, 0.47f};           /* of the stick, on the floor */

/* What the pilot moves, one after the other, as it stands at 0. BEGIN gets the
 * first vertex of each, and the end. */
static void add_held(Verts *to, int begin[PARTS_HELD + 1])
{
    for (int k = 0; k < 2; ++k) {
        /* The outer one is the left one. */
        const float x = -0.325f - 0.034f * (float)(1 - k), z = 0.27f;
        begin[PART_THROTTLES + k] = to->count;
        const Vec3 arm[3] = {{x, CONSOLE + 0.015f, z}, {x, CONSOLE + 0.06f, z + 0.010f}, {x, CONSOLE + 0.105f, z + 0.024f}};
        tube(to, arm, 3, 0.0052f, grey(0.5f));
        int first = to->count;
        soft_box(to, x - 0.0145f, -0.028f, -0.026f, x + 0.0145f, 0.030f, 0.026f, 0.010f, grey(0.15f));
        soft_box(to, x - 0.0125f, -0.030f, -0.018f, x + 0.0125f, 0.039f, 0.012f, 0.009f, grey(0.17f));
        for (int i = 0; i < 2; ++i)
            bolt(to, vec(x - 0.0145f, 0.012f - 0.022f * (float)i, 0.002f), vec(-1, 0, 0), 0.0055f, grey(0.32f));
        for (int i = first; i < to->count && !to->full; ++i) {
            to->data[i].at = plus(vec(0, CONSOLE + 0.122f, z + 0.030f), lean(to->data[i].at, 0, -0.25f), 1);
            to->data[i].normal = lean(to->data[i].normal, 0, -0.25f);
        }
    }
    for (int k = 0; k < 2; ++k) {
        const float x = k ? 1 : -1, z = 1.03f;
        begin[PART_PEDALS + k] = to->count;
        soft_box(to, x*0.07f, -0.92f, z - 0.01f, x*0.17f, -0.77f, z + 0.015f, 0.010f, grey(0.17f));
        for (int i = 0; i < 4; ++i)
            soft_box(to, x*0.08f, -0.905f + 0.034f * (float)i, z - 0.017f, x*0.16f, -0.891f + 0.034f * (float)i,
                     z, 0.004f, grey(0.12f));
        cone(to, vec(x*0.12f, -0.83f, z), vec(x*0.12f, -0.70f, 1.35f), 0.01f, 0.01f, 10, grey(0.20f));
    }
    begin[PART_STICK] = to->count;
    static const float column[][2] = {{0, 0.017f}, {0.28f, 0.0145f}, {0.31f, 0.0145f}, {0.31f, 0.020f}, {0.322f, 0.022f},
                                      {0.334f, 0.020f}, {0.334f, 0}};
    static const float hand[][2] = {{0, 0.024f}, {0.006f, 0.029f}, {0.013f, 0.028f}, {0.020f, 0.0185f}, {0.045f, 0.0175f},
                                    {0.070f, 0.0195f}, {0.090f, 0.0190f}, {0.104f, 0.0200f}, {0.116f, 0.0235f},
                                    {0.128f, 0.0245f}, {0.136f, 0.0225f}, {0.141f, 0.017f}, {0.142f, 0}};
    turned_shape(to, vec(0, FLOOR + 0.10f, 0.47f), vec(0, 0.32f, -0.07f), column, 7, 24, grey(0.33f));
    turned_shape(to, vec(0, -0.607f, 0.40f), vec(0, 1, 0.10f), hand, 13, 32, grey(0.14f));
    /* Trigger and buttons. */
    soft_box(to, -0.005f, -0.515f, 0.425f, 0.005f, -0.488f, 0.442f, 0.004f, grey(0.30f));
    bolt(to, vec(-0.021f, -0.495f, 0.408f), vec(-1, 0.2f, -0.3f), 0.005f, grey(0.45f));
    cone(to, vec(0.008f, -0.466f, 0.402f), vec(0.008f, -0.458f, 0.399f), 0.005f, 0.006f, 10,
         vec(0.62f, 0.10f, 0.08f));
    cone(to, vec(-0.009f, -0.466f, 0.402f), vec(-0.009f, -0.459f, 0.399f), 0.006f, 0.005f, 10,
         grey(0.6f));
    begin[PARTS_HELD] = to->count;
}

/* The boot goes from the floor to the stick. */
static void add_boot(Verts *to, float side, float back)
{
    enum { FOLDS = 12 };
    const Vec3 foot = {0, FLOOR, 0.47f};
    Vec3 way = plus(plus(PIVOT, lean(vec(0, 0.10f, 0), side, back), 1), foot, -1);
    float folds[FOLDS][2], tall = sqrtf(way.x * way.x + way.y * way.y + way.z * way.z);
    for (int i = 0; i < FOLDS; ++i) {
        float t = (float)i / (FOLDS - 1);
        folds[i][0] = tall * t;
        folds[i][1] = 0.078f - 0.052f * t + (i & 1 ? 0.0045f : -0.002f);
    }
    turned_shape(to, foot, way, folds, FOLDS, 20, DARK);
}

/* The back of the seat. The game's view to the rear leaves it out, as it would
 * hide all. */
static void add_seat_back(Verts *to)
{
    for (int s = -1; s <= 1; s += 2) {
        float x = (float)s;
        /* Rails, wings of the head rest and the belts for the shoulders. */
        soft_box(to, x*0.175f, -0.80f, -0.455f, x*0.225f, 0.17f, -0.40f, 0.008f, grey(0.24f));
        for (int i = 0; i < 9; ++i)
            bolt(to, vec(x*0.20f, -0.52f + 0.08f * (float)i, -0.40f), vec(0, 0, 1), 0.005f, grey(0.40f));
        soft_box(to, x*0.115f, -0.05f, -0.40f, x*0.165f, 0.15f, -0.27f, 0.016f, grey(0.20f));
        const Knot belt[5] = {{{x*0.07f, -0.03f, -0.255f}, {0, 0.3f, 1}, 0.021f, 0.003f},
                              {{x*0.075f, -0.10f, -0.262f}, {0, 0, 1}, 0.021f, 0.003f},
                              {{x*0.09f, -0.25f, -0.265f}, {0, 0, 1}, 0.021f, 0.003f},
                              {{x*0.115f, -0.42f, -0.268f}, {0, 0, 1}, 0.021f, 0.003f},
                              {{x*0.14f, -0.60f, -0.272f}, {0, 0, 1}, 0.021f, 0.003f}};
        bar(to, belt, 5, 0.002f, grey(0.32f));
        soft_box(to, x*0.063f, -0.29f, -0.27f, x*0.117f, -0.25f, -0.255f, 0.004f, grey(0.52f));
    }
    soft_box(to, -0.19f, -0.72f, -0.40f, 0.19f, -0.42f, -0.27f, 0.035f, SEAT);
    soft_box(to, -0.185f, -0.43f, -0.40f, 0.185f, -0.11f, -0.27f, 0.035f, SEAT);
    soft_box(to, -0.105f, -0.075f, -0.38f, 0.105f, 0.135f, -0.255f, 0.030f, DARK);
    soft_box(to, -0.16f, -0.80f, -0.45f, 0.16f, 0.20f, -0.37f, 0.014f, grey(0.21f));
    soft_box(to, -0.13f, 0.16f, -0.47f, 0.13f, 0.225f, -0.36f, 0.020f, grey(0.26f));
}

/* ---- The instrument panel -------------------------------------------------- */

/* In pixels of the largest art: the dials, how deep in mm, and how bright. */
static const struct { float x, y, r, depth, level; } DIALS[] = {
    {319.4f, 84.5f, 48, 9, 0.16f}, {833.5f, 84.5f, 48, 9, 0.16f},
    {377.5f, 587.5f, 87, 11, 0}, {393.5f, 771.5f, 76, 11, 0.26f}, {589, 730.5f, 80, 14, 0.10f},
    {229, 781.5f, 70, 9, 0.26f}, {76.5f, 779, 69, 9, 0.23f}, {803.5f, 587.5f, 83, 11, 0.36f},
    {798, 774.5f, 83, 11, 0.19f}, {590, 970.5f, 85, 11, 0.26f}, {1043, 1091, 82, 11, 0.19f},
    {778, 932, 52, 4.5f, 0.32f}, {883, 932, 52, 4.5f, 0.32f}, {991.5f, 932, 52, 4.5f, 0.36f}, {1096.5f, 932, 52, 4.5f, 0.36f},
    {778, 1037, 52, 4.5f, 0.36f}, {883, 1037, 52, 4.5f, 0.36f}, {778, 1141.5f, 52, 4.5f, 0.36f}, {883, 1141.5f, 52, 4.5f, 0.36f},
};
/* The scale of the flaps is lighter: its dial, middle, radius from and to, brightness. */
enum { FLAPS_DIAL = 6 };
static const float FLAPS[5] = {73.5f, 780.5f, 36, 70, 0.45f};
/* A radar screen, and red glass: dark and lit. */
static const Vec3 SCREEN = {0.098f, 0.165f, 0.098f}, RED_GLASS[2] = {{0.235f, 0.098f, 0.098f}, {0.627f, 0.098f, 0.098f}};
/* Large round buttons. */
static const float PUSHES[][2] = {{265, 424}, {551, 1106}};
/* The white button for the rounds: middle and half of its size. */
static const float RESET[4] = {369.8f, 937.4f, 8.3f, 12};
/* The upper edge of the panel on the left. It is as in a mirror on the right,
 * where the middle is not that of the art. */
static const float OUTLINE[][2] = {{0, 550}, {72, 480}, {100, 452}, {120, 436}, {140, 426}, {200, 395}, {229, 382}};
static const float TWICE_MIDDLE = 1164.6f;
/* Ribbed wheels: middle, and half of the height. */
static const float WHEELS[][3] = {
    {157.4f, 901.5f, 20.5f}, {213.2f, 901.5f, 20.5f}, {267.6f, 901.5f, 20.5f},
    {22.4f, 1005, 20.5f}, {77, 1005, 20.5f}, {132, 1005, 20.5f}, {186.5f, 1005, 20.5f},
    {241.5f, 1005, 20.5f}, {296, 1005, 20.5f}, {350.6f, 1005, 20.5f}, {404.7f, 1005, 20.5f},
    {28.5f, 1110.5f, 19.5f}, {55, 1110.5f, 19.5f}, {416.8f, 1110.5f, 19.5f}, {443.5f, 1110.5f, 19.5f},
    {570, 1164, 19.5f}, {597, 1164, 19.5f},
};
/* White knobs that never move: place, radius, flutes. */
static const struct { float x, y, r; int flutes; } GRIPS[] = {
    {304.5f, 522, 11.5f, 14}, {667, 826.5f, 16.5f, 6}, {735, 841.5f, 15, 14},
    {512.5f, 1044.5f, 21, 6}, {667, 1044.5f, 21, 6},
};
/* The horizon: middle, radius of the ball and of the ring around it. */
static const float HORIZON[4] = {589, 730.5f, 62, 80};
/* So far the ball below it goes to each side. */
static const float SLIP_WAY = 21.5f;
/* Levers and knobs that turn. An angle is 0 for up and turns to the
 * right. FIRST is that of position 0. */
static const struct control {
    float x, y;
    int which;                  /* SWITCH_..., or -1: never moves */
    bool lever;
    float radius, first, step;  /* of the nut or knob, degrees */
} CONTROLS[] = {
    {72, 924, SWITCH_MASTER_ARM, true, 13, 0, 180},
    {442, 932, SWITCH_GUN_RATE, true, 13, 0, 180},
    {651, 1103.5f, SWITCH_FUEL_DOOR, true, 13, -90, 180},
    {907, 429, -1, true, 17, 90, 0},
    {201, 579, SWITCH_HUD_MODE, false, 29, 0, 45},
    {244, 1153, SWITCH_RELEASE_MODE, false, 29, -90, 45},
    {128, 1154, -1, false, 21, 0, 0},
    {363, 1154, -1, false, 21, -135, 0},
};
/* Radius of the button on the release knob. */
static const float JETTISON = 18.5f;
static const struct { float x0, y0, x1, y1, corner, depth; } TV = {904.5f, 619, 1138.5f, 853, 31, 10};
/* The art's own size, the row where the lower part begins, which leans to the
 * pilot, and the end of the frame of the HUD. */
enum { ART_WIDTH = 1152, FOLD = 868, HUD_END = 377 };
static const float LEAN = 0.42f, DISTANCE = 0.75f;

typedef struct {
    const struct CockpitGl *c;
    float size, art;            /* metres and pixels of the picture for one of the largest art */
    float shift;                /* rows of the largest art that the picture has all lower */
    const unsigned char *solid; /* for each pixel of the largest art: 1 panel, from 2 on PLATES */
    int rows;                   /* of these */
} Panel;

/* Rows of the picture and of the largest art. */
static float to_row(const Panel *p, float y)
{
    return (y + p->shift) * p->art;
}

static float from_row(const Panel *p, float row)
{
    return row / p->art - p->shift;
}

/* From the largest art, and a height above it in metres. */
static Vec3 on_panel(const Panel *p, float x, float y, float height)
{
    float top = from_row(p, (float)p->c->top), down = fmaxf(0, y - FOLD) * p->size;
    float flat_y = (top - fminf(y, FOLD)) * p->size, s = sinf(p->c->lean), c = cosf(p->c->lean);
    Vec3 at = {(x - ART_WIDTH / 2.0f) * p->size, flat_y, DISTANCE};
    return y > FOLD ? plus(vec(at.x, at.y - down * c, at.z - down * s), vec(0, s, -c), height)
                    : plus(at, vec(0, 0, -1), height);
}

static Vert art_vert(const Panel *p, float x, float y, float height, float level)
{
    Vec3 n = y > FOLD ? vec(0, sinf(p->c->lean), -cosf(p->c->lean)) : vec(0, 0, -1);
    return (Vert){on_panel(p, x, y, height), n, x * p->art / (float)p->c->width,
                  to_row(p, y) / (float)p->c->height, grey(level)};
}

/* In its own colour, in the light of the game. */
static Vert own_colour(const Panel *p, float x, float y, float height, Vec3 colour)
{
    Vert v = art_vert(p, x, y, height, 1);
    v.colour = plus(grey(2), colour, 1);
    v.u = fmaxf(v.u, 0.001f);        /* the walls beside the instruments, without ink */
    return v;
}

static Vert own_vert(const Panel *p, float x, float y, float height, float level)
{
    return own_colour(p, x, y, height, grey(level));
}

/* The edge of a dial throws a shadow, mostly from above. */
static float dial_light(int which, float x, float y)
{
    float dx = x - DIALS[which].x, dy = y - DIALS[which].y, away = hypotf(dx, dy), r = DIALS[which].r;
    float edge = SDL_clamp((away - 0.8f * r) / (0.2f * r), 0.0f, 1.0f);
    return away > 0 ? 1 - edge * edge * (0.30f - 0.22f * dy / away) : 1;
}

/* A dial, its wall and a ring around it. */
static void add_dial(Verts *to, const Panel *p, int which)
{
    enum { SIDES = 64, RINGS = 5 };
    static const float far[RINGS] = {0.8f, 0.87f, 0.92f, 0.96f, 1};
    const float x = DIALS[which].x, y = DIALS[which].y, r = DIALS[which].r, height = -DIALS[which].depth / 1000;
    const Vec3 colour = DIALS[which].level > 0 ? grey(DIALS[which].level) : SCREEN;
    Vert middle = own_colour(p, x, y, height, colour), last[RINGS + 3];
    for (int i = 0; i <= SIDES; ++i) {
        float t = 2 * SDL_PI_F * (float)i / SIDES, cx = cosf(t), cy = sinf(t);
        Vert now[RINGS + 3];
        for (int k = 0; k < RINGS; ++k) {
            float ax = x + cx * r * far[k], ay = y + cy * r * far[k];
            now[k] = own_colour(p, ax, ay, height, plus(vec(0, 0, 0), colour, dial_light(which, ax, ay)));
        }
        for (int k = RINGS; k < RINGS + 3; ++k) {
            const float out = k == RINGS + 2 ? r + 3.5f : r;
            now[k] = art_vert(p, x + cx * out, y + cy * out, k == RINGS ? height : k == RINGS + 1 ? 0.0022f : 0, 1);
            now[k].u = -1;
            now[k].colour = grey(k == RINGS ? 0.07f : 0.24f);
            now[k].normal = k == RINGS + 2 ? plus(now[k].normal, vec(cx, -cy, 0), 0.8f) : vec(-cx, cy, 0);
        }
        if (i) {
            put(to, middle), put(to, last[0]), put(to, now[0]);
            for (int k = 0; k < RINGS + 2; ++k)
                if (k != RINGS - 1) put_quad(to, last[k], now[k], now[k + 1], last[k + 1]);
        }
        memcpy(last, now, sizeof last);
    }
}

/* The lighter quarter of the dial for the flaps. */
static void add_flaps(Verts *to, const Panel *p)
{
    enum { STEPS = 24, RINGS = 5 };
    const float height = -DIALS[FLAPS_DIAL].depth / 1000 + 0.0001f;
    Vert last[RINGS];
    for (int i = 0; i <= STEPS; ++i) {
        const float t = SDL_PI_F / 2 * (float)i / STEPS, cx = cosf(t), cy = sinf(t);
        float till = FLAPS[3];
        while (hypotf(FLAPS[0] + cx * till - DIALS[FLAPS_DIAL].x, FLAPS[1] + cy * till - DIALS[FLAPS_DIAL].y) >
               DIALS[FLAPS_DIAL].r) till -= 0.2f;
        Vert now[RINGS];
        for (int k = 0; k < RINGS; ++k) {
            float far = FLAPS[2] + (till - FLAPS[2]) * (float)k / (RINGS - 1), x = FLAPS[0] + cx * far, y = FLAPS[1] + cy * far;
            now[k] = own_vert(p, x, y, height, FLAPS[4] * dial_light(FLAPS_DIAL, x, y));
        }
        for (int k = 0; i && k < RINGS - 1; ++k) put_quad(to, last[k], now[k], now[k + 1], last[k + 1]);
        memcpy(last, now, sizeof last);
    }
}

/* Red glass with grooves in a round frame. */
static void add_push(Verts *to, const Panel *p, float x, float y)
{
    enum { SIDES = 48, FRAME_RINGS = 5, GROOVES = 13 };
    static const float far[FRAME_RINGS] = {29.5f, 28.5f, 25, 21.8f, 21}, high[FRAME_RINGS] = {0, 0.0034f, 0.0046f, 0.0040f, 0.0022f};
    for (int i = 0; i < SIDES; ++i) {
        const float a = 2 * SDL_PI_F * (float)i / SIDES, b = 2 * SDL_PI_F * (float)(i + 1) / SIDES;
#define AT(R, H, A, COLOUR) own_colour(p, x + (R) * cosf(A), y + (R) * sinf(A), H, COLOUR)
        for (int k = 0; k < FRAME_RINGS - 1; ++k) {
            /* Outside it looks away from the middle, inside to it. */
            static const float slope[FRAME_RINGS - 1] = {0.75f, 0.30f, -0.35f, -0.70f};
            const Vec3 one = grey(0.46f * (1 - slope[k] * sinf(a))), two = grey(0.46f * (1 - slope[k] * sinf(b)));
            put_quad(to, AT(far[k], high[k], a, one), AT(far[k], high[k], b, two),
                     AT(far[k + 1], high[k + 1], b, two), AT(far[k + 1], high[k + 1], a, one));
        }
        for (int k = 0; k < GROOVES; ++k) {
            const float r0 = 21 * (float)k / GROOVES, r1 = 21 * (float)(k + 1) / GROOVES;
            const float h0 = 0.0042f - 0.0018f * r0 * r0 / 441, h1 = 0.0042f - 0.0018f * r1 * r1 / 441;
            const Vec3 one = plus(vec(0, 0, 0), RED_GLASS[k % 2 == 0], 1 - 0.18f * sinf(a) * r1 / 21);
            const Vec3 two = plus(vec(0, 0, 0), RED_GLASS[k % 2 == 0], 1 - 0.18f * sinf(b) * r1 / 21);
            put_quad(to, AT(r0, h0, a, one), AT(r0, h0, b, two), AT(r1, h1, b, two), AT(r1, h1, a, one));
        }
#undef AT
    }
}

static void add_reset(Verts *to, const Panel *p)
{
    enum { RINGS = 4 };
    static const float less[RINGS] = {0, 0, 1.2f, 3}, high[RINGS] = {0, 0.0040f, 0.0052f, 0.0056f}, level[RINGS] = {0.35f, 0.72f, 0.90f, 0.95f};
    Vert last[RINGS], middle = own_vert(p, RESET[0], RESET[1], high[RINGS - 1], 0.97f);
    for (int i = 0; i <= AROUND; ++i) {
        Vert now[RINGS];
        for (int k = 0; k < RINGS; ++k) {
            float at[2], n[2];
            corner(i % AROUND, RESET[2] - less[k], RESET[3] - less[k], 6.5f - less[k], at, n);
            now[k] = own_vert(p, RESET[0] + at[0], RESET[1] + at[1], high[k], level[k] * (k < 3 ? 0.88f - 0.18f * n[1] : 1));
        }
        for (int k = 0; i && k < RINGS - 1; ++k) put_quad(to, last[k], now[k], now[k + 1], last[k + 1]);
        if (i) put(to, middle), put(to, last[RINGS - 1]), put(to, now[RINGS - 1]);
        memcpy(last, now, sizeof last);
    }
}

/* The picture on the screen, and the walls around it. */
static void add_screen(Verts *to, const Panel *p)
{
    const float n = TV.corner, x0 = TV.x0, y0 = TV.y0, x1 = TV.x1, y1 = TV.y1, height = -TV.depth / 1000;
    const float at[8][2] = {{x0+n, y0}, {x1-n, y0}, {x1, y0+n}, {x1, y1-n}, {x1-n, y1}, {x0+n, y1}, {x0, y1-n}, {x0, y0+n}};
    for (int i = 0; i < 8; ++i) {
        const float *a = at[i], *b = at[(i + 1) % 8];
        Vert q[4] = {art_vert(p, a[0], a[1], height, 1), art_vert(p, b[0], b[1], height, 1),
                     art_vert(p, b[0], b[1], 0, 1), art_vert(p, a[0], a[1], 0, 1)};
        Vert picture[3] = {art_vert(p, at[0][0], at[0][1], height, 1), q[0], q[1]};
        for (int k = 0; i > 0 && i < 7 && k < 3; ++k) {
            const float *c = k == 0 ? at[0] : k == 1 ? a : b;
            picture[k].u = fmaxf((c[0] - x0) / (x1 - x0), 0.001f);
            picture[k].v = (y1 - c[1]) / (y1 - y0);
            put(to, picture[k]);
        }
        for (int k = 0; k < 4; ++k) q[k].u = -1, q[k].colour = grey(k < 2 ? 0.07f : 0.24f);
        put_quad(to, q[0], q[1], q[2], q[3]);
    }
}

static Vec3 behind(const Panel *p, float x, float y);

static void add_wheel(Verts *to, const Panel *p, const float wheel[3])
{
    enum { RIBS = 8, PARTS = 4 * RIBS };
    const float half = 5.2f, high = 0.005f;
    Vert last[4];
    for (int i = 0; i <= PARTS; ++i) {
        /* Up, along the rib, down, along the gap. */
        const bool rib = i % 4 == 1 || i % 4 == 2;
        const float t = SDL_PI_F * ((float)i + (i % 4 == 0 ? 0.35f : i % 4 == 3 ? -0.35f : 0)) / PARTS, far = rib ? 1 : 0.86f;
        const float y = wheel[1] - wheel[2] * far * cosf(t), up = fmaxf(high * far * sinf(t), 0);
        const float level = (rib ? 0.86f : 0.42f) * (0.50f + 0.40f * sinf(t) + 0.14f * cosf(t));
        Vert now[4] = {own_vert(p, wheel[0] - half, y, 0, 0.16f), own_vert(p, wheel[0] - half, y, up, level),
                       own_vert(p, wheel[0] + half, y, up, level), own_vert(p, wheel[0] + half, y, 0, 0.12f)};
        for (int k = 0; i && k < 3; ++k) put_quad(to, last[k], now[k], now[k + 1], last[k + 1]);
        memcpy(last, now, sizeof last);
    }
}

static void add_grip(Verts *to, const Panel *p, float x, float y, float r, int flutes)
{
    enum { SIDES = 84, RINGS = 6 };
    /* Base, side of the body, a round edge and the top. */
    static const float wide[RINGS] = {1, 0.97f, 0.84f, 0.80f, 0.70f, 0}, high[RINGS] = {0, 0.0025f, 0.0027f, 0.0085f, 0.0098f, 0.0102f},
                       level[RINGS] = {0.30f, 0.36f, 0.42f, 0.60f, 0.68f, 0.70f};
    float tall = 0.75f + r / 60;
    Vert last[RINGS];
    for (int i = 0; i <= SIDES; ++i) {
        float t = 2 * SDL_PI_F * (float)i / SIDES, groove = 1 - fabsf(cosf(t * (float)flutes / 2));
        float flute = 1 - 0.16f * groove;
        Vert now[RINGS];
        for (int k = 0; k < RINGS; ++k) {
            float far = r * wide[k] * (k > 1 && k < 5 ? flute * 1.06f : 1);
            now[k] = art_vert(p, x + far * cosf(t), y + far * sinf(t), high[k] * tall,
                              level[k] * (k > 1 && k < 4 ? 1 - 0.55f * groove : 1));
            now[k].u = -1;
            float up = k == 0 || k == 2 || k == 3 ? 0.25f : k == 4 ? 1.5f : 4;
            now[k].normal = unit(plus(vec(cosf(t), -sinf(t), 0), now[k].normal, up));
        }
        for (int k = 0; i && k < RINGS - 1; ++k) put_quad(to, last[k], now[k], now[k + 1], last[k + 1]);
        memcpy(last, now, sizeof last);
    }
}

/* ---- What joins the panel with the cockpit --------------------------------- */

/* In the colour of the panel, so that it has the same light. */
static Vert plain_vert(const Panel *p, float x, float y, float height, float level)
{
    return own_vert(p, x, y, height, 0.32f * level);
}

/* A round lip along a line in the plane of the panel. */
static void add_lip(Verts *to, const Panel *p, const float (*line)[2], int count, float wide,
                    float high, float level)
{
    enum { PARTS = 8 };
    Vert last[PARTS + 1];
    for (int i = 0; i < count; ++i) {
        const float *a = line[i ? i - 1 : 0], *b = line[i < count - 1 ? i + 1 : i];
        float dx = b[0] - a[0], dy = b[1] - a[1], far = fmaxf(hypotf(dx, dy), 1e-3f);
        Vert now[PARTS + 1];
        for (int k = 0; k <= PARTS; ++k) {
            float t = SDL_PI_F * (float)k / PARTS, out = -cosf(t);
            float x = line[i][0] + dy / far * wide * out, y = line[i][1] - dx / far * wide * out;
            /* Light comes from above. */
            float lit = 1 + 0.45f * out * dx / far;
            now[k] = plain_vert(p, x, y, high * sinf(t), level * lit);
            now[k].normal = unit(plus(vec(now[k].normal.x, now[k].normal.y, now[k].normal.z * sinf(t)),
                                      vec(dy / far, dx / far, 0), out));
            if (i && k) put_quad(to, last[k - 1], now[k - 1], now[k], last[k]);
        }
        memcpy(last, now, sizeof last);
    }
}

static float top_of(float x)
{
    size_t i = 1;
    x = fminf(x, TWICE_MIDDLE - x);
    while (i < SDL_arraysize(OUTLINE) && OUTLINE[i][0] < x) ++i;
    if (i == SDL_arraysize(OUTLINE)) return OUTLINE[i - 1][1];
    const float *a = OUTLINE[i - 1], *b = OUTLINE[i];
    return a[1] + (b[1] - a[1]) * (x - a[0]) / (b[0] - a[0]);
}

/* The edge of the glare shield, which goes on to the rails of the canopy. Then boards from the instruments to the walls. */
static void add_surroundings(Verts *to, const Panel *p)
{
    enum { STEP = 8, SIDE = 184, BESIDE = SIDE / STEP, ACROSS = ART_WIDTH / STEP,
           COUNT = ACROSS + 1 + 2 * BESIDE, AVERAGE = 12 };
    const float RAIL = 676, bottom = from_row(p, (float)p->c->height);
    float top[ART_WIDTH], line[COUNT][2];
    for (int x = 0; x < ART_WIDTH; ++x) top[x] = top_of((float)x + 0.5f);
    for (int i = 0; i <= ACROSS; ++i) {
        float sum = 0;
        int x = SDL_min(i * STEP, ART_WIDTH - 1), reach = SDL_min(AVERAGE, SDL_min(x, ART_WIDTH - 1 - x));
        for (int k = -reach; k <= reach; ++k) sum += top[x + k];
        line[BESIDE + i][0] = (float)(i * STEP);
        line[BESIDE + i][1] = sum / (float)(2 * reach + 1);
    }
    for (int s = 0; s < 2; ++s) {
        float from = line[s ? BESIDE + ACROSS : BESIDE][1];
        for (int i = 1; i <= BESIDE; ++i) {
            float t = (float)i / BESIDE, *at = line[s ? BESIDE + ACROSS + i : BESIDE - i];
            at[0] = s ? (float)(ART_WIDTH + i * STEP) : (float)(-i * STEP);
            at[1] = from + (RAIL - from) * (1 - (1 - t) * (1 - t));
        }
    }
    for (int s = 0; s < 2; ++s) {
        for (int i = 0; i < BESIDE; ++i) {
            const float *a = line[s ? BESIDE + ACROSS + i : i], *b = a + 2;
            const float rows[3] = {0, FOLD, bottom};
            for (int k = 0; k < 2; ++k) {
                float ya = k ? rows[k] : a[1], yb = k ? rows[k] : b[1], end = SDL_min(rows[k + 1], bottom);
                put_quad(to, plain_vert(p, a[0], ya, -0.003f, 0.92f), plain_vert(p, b[0], yb, -0.003f, 0.92f),
                         plain_vert(p, b[0], end, -0.003f, 0.80f), plain_vert(p, a[0], end, -0.003f, 0.80f));
            }
        }
        /* The seam at the edge of the instruments, and screws. */
        float x = s ? ART_WIDTH : 0, out = s ? 1.0f : -1.0f;
        const float seam[4][2] = {{x, line[s ? BESIDE + ACROSS : BESIDE][1]}, {x, FOLD - 1}, {x, FOLD + 1},
                                  {x, bottom}};
        add_lip(to, p, seam, 4, 4, 0.0025f, 0.75f);
        for (int i = 0; i < 4; ++i) {
            float y = 740 + 140 * (float)i;
            Vec3 low = on_panel(p, x + out * 22, y, -0.003f), high = on_panel(p, x + out * 22, y, -0.001f);
            cone(to, low, high, 7 * p->size, 6 * p->size, 14, grey(0.42f));
        }
    }
    for (int i = 0; i < COUNT - 1; ++i)
        flat(to, on_panel(p, line[i][0], line[i][1], 0), on_panel(p, line[i + 1][0], line[i + 1][1], 0),
             behind(p, line[i + 1][0], line[i + 1][1]), behind(p, line[i][0], line[i][1]), grey(0.17f));
    flat(to, on_panel(p, 0, bottom, 0), on_panel(p, ART_WIDTH, bottom, 0), behind(p, ART_WIDTH, bottom),
         behind(p, 0, bottom), grey(0.17f));
    add_lip(to, p, line, COUNT, 7, 0.009f, 0.5f);
    const float low[2][2] = {{ART_WIDTH + SIDE, bottom}, {-SIDE, bottom}};
    add_lip(to, p, low, 2, 5, 0.004f, 0.6f);
}

static bool in_dial(float x, float y)
{
    for (size_t i = 0; i < SDL_arraysize(DIALS); ++i)
        if (hypotf(x - DIALS[i].x, y - DIALS[i].y) < DIALS[i].r + 1) return true;
    float left = x - TV.x0, right = TV.x1 - x, up = y - TV.y0, down = TV.y1 - y;
    return fminf(left, right) > 0 && fminf(up, down) > 0 &&
           fminf(left, right) + fminf(up, down) > TV.corner;
}

/* ---- Plates, housings and screws ------------------------------------------- */

/* Flat parts of the panel, corners up to a 0, and how bright they are. */
static const struct { float level; float at[8][2]; } PLATES[] = {
    {0.31f, {{2, 646}, {137, 509}, {277, 509}, {277, 699}, {2, 699}}},
    {0.22f, {{486, 492}, {700, 492}, {700, 617}, {486, 617}}},
    {0.30f, {{5, 867}, {478, 867}, {478, 1195}, {5, 1195}}},
    {0.37f, {{483, 1078}, {699, 1078}, {699, 1198}, {483, 1198}}},
    {0.38f, {{705, 874}, {1149, 874}, {1149, 1197}, {705, 1197}}},
    /* Behind the handles, and the four lamps on the right. */
    {0.30f, {{326, 386}, {839, 386}, {839, 432}, {326, 432}}},
    {0.22f, {{899, 517}, {1056, 517}, {1093, 552}, {1093, 604}, {899, 604}}},
};
/* Housings of the instruments: outside, radius of its corners, middle and radius
 * of the hole, brightness, and which corners have a screw: 1 upper left, 2 upper
 * right, 4 lower left, 8 lower right. A radius of 0 is the hole of the screen. */
static const struct housing { float x0, y0, x1, y1, corner, x, y, r, level; int screws; } HOUSINGS[] = {
    {280, 491, 474, 686, 12, 377.5f, 587.5f, 87, 0.36f, 14}, {3, 707, 149, 854, 10, 76.5f, 779, 69, 0.38f, 15},
    {152, 707, 304, 854, 10, 229, 781.5f, 70, 0.38f, 15}, {308, 692, 474, 854, 10, 393.5f, 771.5f, 76, 0.36f, 15},
    {706, 493, 896, 682, 34, 803.5f, 587.5f, 83, 0.34f, 15}, {706, 687, 889, 865, 10, 798, 774.5f, 83, 0.36f, 11},
    {484, 622, 698, 858, 10, 589, 730.5f, 80, 0.37f, 7}, {483, 874, 699, 1072, 26, 590, 970.5f, 85, 0.33f, 3},
    {944, 988, 1146, 1194, 8, 1043, 1091, 82, 0.27f, 15}, {895, 610, 1149, 863, 16, 1021.5f, 736, 0, 0.31f, 15},
};
/* Other screws: on the plates. */
static const float SCREWS[][2] = {
    {268, 517}, {269, 691}, {61, 582.5f}, {134.5f, 582.5f},
    {16, 874}, {466, 875}, {16, 1181}, {466, 1182}, {43.5f, 1162}, {443, 1169}, {328, 949},
    {492, 1086}, {691, 1086}, {490, 1191}, {691, 1191},
    {713, 885}, {830.5f, 984.5f}, {830.5f, 1089.5f}, {725.5f, 984.5f}, {725.5f, 1089.5f}, {713, 1187}, {936, 984.5f}, {1141, 980},
    {494, 499}, {692, 499}, {494, 610}, {692, 610},
    {507.7f, 462.7f}, {662.3f, 462.7f}, {906, 540}, {906, 583},
};

static bool in_plate(int which, float x, float y)
{
    const float (*at)[2] = PLATES[which].at;
    int count = 0;
    bool in = false;
    while (count < 8 && at[count][0] > 0) ++count;
    for (int i = 0, k = count - 1; i < count; k = i++)
        if ((at[i][1] > y) != (at[k][1] > y) &&
            x < (at[k][0] - at[i][0]) * (y - at[i][1]) / (at[k][1] - at[i][1]) + at[i][0]) in = !in;
    return in;
}

/* A head with a cross. */
static void add_screw(Verts *to, const Panel *p, float x, float y, float r, float height)
{
    enum { SIDES = 20 };
    const float high = height + 0.0012f, turn = x * 1.7f + y * 2.3f;
    Vert middle = own_vert(p, x, y, high, 0.62f), last[3];
    for (int i = 0; i <= SIDES; ++i) {
        float t = 2 * SDL_PI_F * (float)i / SIDES, cx = cosf(t), cy = sinf(t), light = 1 - 0.45f * cy - 0.12f * cx;
        Vert now[3] = {own_vert(p, x + cx * r * 0.72f, y + cy * r * 0.72f, high, 0.58f),
                       own_vert(p, x + cx * r, y + cy * r, height + 0.0002f, 0.46f * light),
                       own_vert(p, x + cx * r * 1.28f, y + cy * r * 1.28f, height + 0.0002f, 0.15f)};
        now[1].normal = unit(plus(now[1].normal, vec(cx, -cy, 0), 0.9f));
        if (i) {
            put(to, middle), put(to, last[0]), put(to, now[0]);
            put_quad(to, last[0], now[0], now[1], last[1]);
            put_quad(to, last[1], now[1], now[2], last[2]);
        }
        memcpy(last, now, sizeof last);
    }
    for (int k = 0; k < 2; ++k) {
        float a = turn + (float)k * SDL_PI_F / 2, ax = cosf(a) * r * 0.62f, ay = sinf(a) * r * 0.62f;
        float bx = -sinf(a) * r * 0.13f, by = cosf(a) * r * 0.13f, at = high + 0.00015f;
        put_quad(to, own_vert(p, x - ax - bx, y - ay - by, at, 0.10f), own_vert(p, x + ax - bx, y + ay - by, at, 0.10f),
                 own_vert(p, x + ax + bx, y + ay + by, at, 0.10f), own_vert(p, x - ax + bx, y - ay + by, at, 0.10f));
    }
}

/* How far outside a rectangle with round corners a place is. */
static float outside(const struct housing *o, float x, float y)
{
    float dx = fabsf(x - (o->x0 + o->x1) / 2) - (o->x1 - o->x0) / 2 + o->corner;
    float dy = fabsf(y - (o->y0 + o->y1) / 2) - (o->y1 - o->y0) / 2 + o->corner;
    return hypotf(fmaxf(dx, 0), fmaxf(dy, 0)) + fminf(fmaxf(dx, dy), 0) - o->corner;
}

/* And the screen, whose corners are cut. */
static float outside_screen(float x, float y)
{
    float dx = fabsf(x - (TV.x0 + TV.x1) / 2) - (TV.x1 - TV.x0) / 2, dy = fabsf(y - (TV.y0 + TV.y1) / 2) - (TV.y1 - TV.y0) / 2;
    return fmaxf(fmaxf(dx, dy), (dx + dy + TV.corner) * 0.7071f);
}

/* A raised plate with a hole, and round edges. */
static void add_housing(Verts *to, const Panel *p, const struct housing *o)
{
    enum { SIDES = 160, RINGS = 7 };
    const float high = 0.0022f;
    Vert last[RINGS];
    for (int i = 0; i <= SIDES; ++i) {
        float t = 2 * SDL_PI_F * (float)i / SIDES, cx = cosf(t), cy = sinf(t), r[2] = {0, o->r + 0.8f};
        for (int k = 0; k < (o->r > 0 ? 1 : 2); ++k) {
            float low = 0, up = 400;
            for (int n = 0; n < 18; ++n) {
                float middle = (low + up) / 2, x = o->x + cx * middle, y = o->y + cy * middle;
                *(k ? outside_screen(x, y) - 1 > 0 ? &up : &low : outside(o, x, y) > 0 ? &up : &low) = middle;
            }
            r[k] = low;
        }
        /* Which way the edge looks. */
        const float x = o->x + cx * r[0], y = o->y + cy * r[0];
        float nx = outside(o, x + 0.5f, y) - outside(o, x - 0.5f, y), ny = outside(o, x, y + 0.5f) - outside(o, x, y - 0.5f);
        const float light = 1 - 0.70f * ny - 0.18f * nx, in_light = 1 + 0.60f * cy + 0.15f * cx;
        const float b = r[1], level = o->level;
        Vert now[RINGS] = {own_vert(p, o->x + cx * b, o->y + cy * b, 0, level * 0.35f),
                           own_vert(p, o->x + cx * b, o->y + cy * b, high - 0.0006f, level * in_light * 0.75f),
                           own_vert(p, o->x + cx * (b + 1.8f), o->y + cy * (b + 1.8f), high, level * (1 + in_light) / 2),
                           own_vert(p, x - nx * 2.4f, y - ny * 2.4f, high, level),
                           own_vert(p, x - nx * 0.6f, y - ny * 0.6f, high - 0.0007f, level * light),
                           own_vert(p, x, y, 0.0002f, 0.09f),
                           own_vert(p, x + nx * 2.2f, y + ny * 2.2f, 0.0002f, 0.11f)};
        for (int k = 4; k < 6; ++k) now[k].normal = unit(plus(now[k].normal, vec(nx, -ny, 0), 0.9f));
        for (int k = 0; i && k < RINGS - 1; ++k) put_quad(to, last[k], now[k], now[k + 1], last[k + 1]);
        memcpy(last, now, sizeof last);
    }
    const float in = 7 + o->corner * 0.35f;
    for (int k = 0; k < 4; ++k)
        if (o->screws >> k & 1)
            add_screw(to, p, k & 1 ? o->x1 - in : o->x0 + in, k & 2 ? o->y1 - in : o->y0 + in, 5, high);
}

typedef struct { float x0, y0, x1, y1; } Rect;

/* A sunken strip with a frame of 4 pixels, from BASE up. */
static void add_strip(Verts *to, const Panel *p, Rect r, float base, float level)
{
    const float grow[4] = {0, 1.2f, 2.8f, 4}, high[4] = {base + 0.0002f, base + 0.0012f, base + 0.0012f, base + 0.0001f};
    static const float light[3][4] = {{0.6f, 1.1f, 1.7f, 1}, {1.35f, 1.35f, 1.35f, 1.35f}, {1.9f, 1.15f, 0.6f, 1.3f}};
    put_quad(to, own_vert(p, r.x0, r.y0, high[0], level * 0.9f), own_vert(p, r.x1, r.y0, high[0], level * 0.9f),
             own_vert(p, r.x1, r.y1, high[0], level * 1.1f), own_vert(p, r.x0, r.y1, high[0], level * 1.1f));
    for (int k = 0; k < 3; ++k) for (int i = 0; i < 4; ++i) {
        Vert v[4];
        for (int n = 0; n < 4; ++n) {
            /* Two corners inside, the same two outside. */
            const int at = (i + (n == 1 || n == 2)) % 4, ring = k + (n > 1);
            const float x = at == 1 || at == 2 ? r.x1 + grow[ring] : r.x0 - grow[ring];
            const float y = at > 1 ? r.y1 + grow[ring] : r.y0 - grow[ring];
            v[n] = own_vert(p, x, y, high[ring], level * light[k][i]);
        }
        put_quad(to, v[0], v[1], v[2], v[3]);
    }
}

/* ---- Beside and around the glass of the HUD -------------------------------- */

/* The glass, and what holds it on the left. All of it is on the right, too, as
 * in a mirror. Corners up to a 0, from how high to how low in mm, the width of
 * the round edge, and how bright. */
static const float GLASS_AT[6][2] = {{394, 20}, {413, 2}, {739, 2}, {758, 20}, {758, 372}, {394, 372}};
static const struct slab { float at[6][2]; float high, low, edge, level; } HOLDERS[] = {
    /* Behind the dial and the lamps. */
    {{{350, 2}, {364, 2}, {364, 35}, {339, 35}}, -2, -30, 1.5f, 0.27f},
    {{{274, 140}, {357, 140}, {350, 267}, {312, 267}, {299, 255}}, -0.2f, -40, 1.8f, 0.25f},
    /* The post, in three parts from the outside to the glass. */
    {{{359.5f, 26}, {371, 26}, {371, 383}, {341, 383}}, 9, -6, 2.2f, 0.22f},
    {{{367.5f, 1}, {383, 1}, {379.5f, 376}, {368.5f, 376}}, 13, -6, 2, 0.36f},
    {{{380, 5}, {386, 5}, {396, 376}, {377, 376}}, 5, -6, 1, 0.21f},
};
static const float DIAL_BOX[4] = {263, 33, 366, 142};

static float mirrored(float x, int side)
{
    return side ? ART_WIDTH - x : x;
}

static void add_slab(Verts *to, const Panel *p, const struct slab *o, int side)
{
    const float high = o->high / 1000, low = o->low / 1000, edge = o->edge;
    float at[6][2], in[6][2], normal[6][2], x = 0, y = 0;
    int count = 0;
    for (; count < 6 && o->at[count][1] > 0; ++count) {
        at[count][0] = mirrored(o->at[count][0], side);
        at[count][1] = o->at[count][1];
        x += at[count][0], y += at[count][1];
    }
    x /= (float)count, y /= (float)count;
    for (int i = 0; i < count; ++i) {
        const float *a = at[i], *b = at[(i + 1) % count];
        float dx = b[0] - a[0], dy = b[1] - a[1], far = hypotf(dx, dy);
        float out = (a[0] - x) * dy - (a[1] - y) * dx < 0 ? -1.0f : 1.0f;
        normal[i][0] = out * dy / far;
        normal[i][1] = -out * dx / far;
    }
    for (int i = 0; i < count; ++i) {
        const float *a = normal[(i + count - 1) % count], *b = normal[i];
        const float times = edge / (1 + a[0] * b[0] + a[1] * b[1]);
        in[i][0] = at[i][0] - times * (a[0] + b[0]);
        in[i][1] = at[i][1] - times * (a[1] + b[1]);
    }
    for (int i = 1; i + 1 < count; ++i)
        put(to, own_vert(p, in[0][0], in[0][1], high, o->level)), put(to, own_vert(p, in[i][0], in[i][1], high, o->level)),
            put(to, own_vert(p, in[i + 1][0], in[i + 1][1], high, o->level));
    for (int i = 0; i < count; ++i) {
        const int k = (i + 1) % count;
        const float nx = normal[i][0], ny = normal[i][1], under = high - edge * p->size * 0.8f;
        const float light = o->level * (1 - 0.60f * ny - 0.18f * nx), wall = o->level * (0.55f - 0.25f * ny);
        Vert v[6] = {own_vert(p, in[i][0], in[i][1], high, light), own_vert(p, in[k][0], in[k][1], high, light),
                     own_vert(p, at[k][0], at[k][1], under, light), own_vert(p, at[i][0], at[i][1], under, light),
                     own_vert(p, at[i][0], at[i][1], low, wall * 0.6f), own_vert(p, at[k][0], at[k][1], low, wall * 0.6f)};
        for (int n = 2; n < 6; ++n) v[n].normal = unit(plus(v[n].normal, vec(nx, -ny, 0), n < 4 ? 0.9f : 20));
        put_quad(to, v[0], v[1], v[2], v[3]);
        v[2].colour = v[3].colour = grey(2 + wall);
        put_quad(to, v[3], v[2], v[5], v[4]);
    }
}

static void add_hud_frame(Verts *to, const Panel *p)
{
    static const struct slab BAR = {{{366, 369}, {786, 369}, {786, 386}, {366, 386}}, 3, -6, 2, 0.24f},
                             FOOT = {{{452, 371}, {700, 371}, {716, 380}, {436, 380}}, 6, 2, 2, 0.30f};
    add_slab(to, p, &BAR, 0);
    add_slab(to, p, &FOOT, 0);
    for (int side = 0; side < 2; ++side) {
        for (size_t i = 0; i < SDL_arraysize(HOLDERS); ++i) add_slab(to, p, &HOLDERS[i], side);
        const float *b = DIAL_BOX, x0 = mirrored(b[side ? 2 : 0], side), x1 = mirrored(b[side ? 0 : 2], side);
        const struct housing box = {x0, b[1], x1, b[3], 8, side ? 833.5f : 319.4f, 84.5f, 48, 0.36f, side ? 10 : 5};
        add_housing(to, p, &box);
        /* The box behind it, whose front nobody sees. */
        const struct slab back = {{{b[0] + 2, b[1]}, {b[2], b[1]}, {b[2], b[3]}, {b[0] + 2, b[3]}, {b[0], b[3] - 2}, {b[0], b[1] + 2}},
                                  0, -50, 0.1f, 0.30f};
        for (int i = 0; i < 6; ++i) {
            const float *a = back.at[i], *c = back.at[(i + 1) % 6];
            const float dx = c[0] - a[0], dy = c[1] - a[1], far = hypotf(dx, dy), nx = (side ? -dy : dy) / far, ny = -dx / far;
            const float wall = 0.30f * (0.55f - 0.25f * ny);
            Vert v[4] = {own_vert(p, mirrored(a[0], side), a[1], 0.0002f, wall), own_vert(p, mirrored(c[0], side), c[1], 0.0002f, wall),
                         own_vert(p, mirrored(c[0], side), c[1], -0.05f, wall * 0.6f), own_vert(p, mirrored(a[0], side), a[1], -0.05f, wall * 0.6f)};
            for (int n = 0; n < 4; ++n) v[n].normal = vec(nx, -ny, 0);
            put_quad(to, v[0], v[1], v[2], v[3]);
        }
        add_screw(to, p, mirrored(354, side), 15, 4, -0.002f);
        add_screw(to, p, mirrored(328, side), 258.5f, 4, -0.0002f);
        for (int i = 0; i < 6; ++i) add_screw(to, p, mirrored(375, side), 22 + 66 * (float)i, 3.2f, 0.013f);
    }
}

/* ---- Below the glare shield ------------------------------------------------ */

/* The lip around the striped plate on the left, and a place to see all of it
 * from. The one on the right is as in a mirror. */
static const float STRIPED[][2] = {
    {320.5f, 460}, {320.5f, 395}, {318.5f, 387}, {312, 383.5f}, {260, 383.5f}, {243, 386}, {227, 390}, {210, 397},
    {193, 405}, {177, 414}, {160, 423.5f}, {143.5f, 433.5f}, {135, 439}, {133.2f, 443.5f}, {134.5f, 449}, {140, 458.5f},
    {147.5f, 470}, {153.5f, 479}, {158.5f, 481.5f}, {164, 480.5f}, {181, 473.5f}, {196, 469.5f}, {211, 468.3f}, {311, 468.3f}, {318, 466},
}, STRIPED_MIDDLE[2] = {235, 432};

static float other_side(float x, int side)
{
    return side ? TWICE_MIDDLE - x : x;
}

typedef struct { float x, y, level; } Spot;

/* Yellow and black, by which part of COUNT corners is where. */
static void add_stripes(Verts *to, const Panel *p, const Spot *corners, int count, float height, int side)
{
    const float EACH = 24, BLACK = 9;
    float from = 1e9f, till = -1e9f;
    for (int i = 0; i < count; ++i) from = fminf(from, corners[i].x + corners[i].y), till = fmaxf(till, corners[i].x + corners[i].y);
    for (int n = 2 * (int)floorf(from / EACH); (float)(n / 2) * EACH < till; ++n) {
        const float limits[2] = {(float)(n / 2) * EACH + (n % 2 ? BLACK : 0), (float)(n / 2) * EACH + (n % 2 ? EACH : BLACK)};
        Spot in[12], out[12];
        int left = count;
        memcpy(in, corners, (size_t)count * sizeof *in);
        for (int k = 0; k < 2 && left; ++k) {
            int kept = 0;
            for (int i = 0; i < left; ++i) {
                const Spot a = in[i], b = in[(i + 1) % left];
                const float way = k ? -1.0f : 1.0f, da = way * (a.x + a.y - limits[k]), db = way * (b.x + b.y - limits[k]);
                if (da >= 0) out[kept++] = a;
                if ((da >= 0) == (db >= 0)) continue;
                const float s = da / (da - db);
                out[kept++] = (Spot){a.x + s * (b.x - a.x), a.y + s * (b.y - a.y), a.level + s * (b.level - a.level)};
            }
            left = kept;
            memcpy(in, out, (size_t)kept * sizeof *in);
        }
        for (int i = 1; i + 1 < left; ++i) for (int k = 0; k < 3; ++k) {
            const Spot *a = &in[k ? i + k - 1 : 0];
            put(to, own_colour(p, other_side(a->x, side), a->y, height,
                               plus(vec(0, 0, 0), n % 2 ? vec(1, 0.96f, 0.1f) : grey(0.10f), a->level)));
        }
    }
}

static void add_striped_plate(Verts *to, const Panel *p, int side)
{
    enum { COUNT = SDL_arraysize(STRIPED) };
    const float FLOOR = 0.0003f, BAND[2] = {4.5f, 11}, x = STRIPED_MIDDLE[0], y = STRIPED_MIDDLE[1];
    float in[COUNT][2][2], line[COUNT + 1][2];
    for (int i = 0; i < COUNT; ++i) {
        const float *a = STRIPED[(i + COUNT - 1) % COUNT], *b = STRIPED[(i + 1) % COUNT];
        const float dx = b[0] - a[0], dy = b[1] - a[1], far = hypotf(dx, dy);
        for (int k = 0; k < 2; ++k) {
            in[i][k][0] = STRIPED[i][0] + dy / far * -BAND[k];
            in[i][k][1] = STRIPED[i][1] + dx / far * BAND[k];
            if ((in[i][k][0] - x) * (in[i][k][0] - x) + (in[i][k][1] - y) * (in[i][k][1] - y) >
                (STRIPED[i][0] - x) * (STRIPED[i][0] - x) + (STRIPED[i][1] - y) * (STRIPED[i][1] - y)) {
                in[i][k][0] = STRIPED[i][0] + dy / far * BAND[k];
                in[i][k][1] = STRIPED[i][1] - dx / far * BAND[k];
            }
        }
    }
    for (int i = 0; i <= COUNT; ++i) {
        /* A lip has its light on the left of its way. */
        const int at = side ? i % COUNT : (COUNT - i) % COUNT;
        line[i][0] = other_side(STRIPED[at][0], side), line[i][1] = STRIPED[at][1];
    }
    for (int i = 0; i < COUNT; ++i) {
        const int next = (i + 1) % COUNT;
        const float *a = STRIPED[i], *b = STRIPED[next];
#define ON(P, LEVEL) own_vert(p, other_side((P)[0], side), (P)[1], FLOOR, LEVEL)
        put(to, ON(STRIPED_MIDDLE, 0.31f)), put(to, ON(in[i][0], 0.31f)), put(to, ON(in[next][0], 0.31f));
        put_quad(to, ON(in[i][0], 0.16f), ON(in[next][0], 0.16f), ON(b, 0.22f), ON(a, 0.22f));
#undef ON
        /* The lip above throws a shadow. */
        float light[2];
        for (int k = 0; k < 2; ++k) light[k] = SDL_clamp(0.62f + (STRIPED[k ? next : i][1] - 400) / 100, 0.62f, 1.0f);
        const Spot band[4] = {{in[i][0][0], in[i][0][1], light[0]}, {in[next][0][0], in[next][0][1], light[1]},
                              {in[next][1][0], in[next][1][1], light[1]}, {in[i][1][0], in[i][1][1], light[0]}};
        add_stripes(to, p, band, 4, FLOOR + 0.0001f, side);
    }
    add_lip(to, p, line, COUNT + 1, 3.6f, 0.0032f, 1.75f);
    add_screw(to, p, other_side(159.5f, side), 454.5f, 8, FLOOR);
    add_screw(to, p, other_side(306, side), 425.5f, 8, FLOOR);
}

/* The beam between the instruments and the glare shield. */
static void add_beam(Verts *to, const Panel *p, int side)
{
    enum { PAIRS = 5, BESIDE = 10, RINGS = 6 };
    static const float pairs[PAIRS][4] = {{130, 432, 154, 487}, {100, 452, 121, 508}, {72, 480, 82, 533}, {36, 515, 40, 570}, {0, 550, 0, 606}};
    static const float along[RINGS] = {0, 0.12f, 0.78f, 0.92f, 1, 1.22f}, high[RINGS] = {0.001f, 0.0055f, 0.0060f, 0.0045f, 0.0002f, 0.0001f};
    static const float level[RINGS] = {0.34f, 0.47f, 0.45f, 0.30f, 0.12f, 0.25f};
    Vert last[RINGS];
    for (int i = 0; i < PAIRS + BESIDE; ++i) {
        float at[4];
        if (i < PAIRS) {
            memcpy(at, pairs[i], sizeof at);
        } else {
            const float t = (float)(i - PAIRS + 1) / BESIDE, down = 1 - (1 - t) * (1 - t);
            at[0] = at[2] = -184 * t;
            at[1] = 550 + (676 - 550) * down;
            at[3] = 606 + (690 - 606) * down;
        }
        Vert now[RINGS];
        for (int k = 0; k < RINGS; ++k) {
            now[k] = own_vert(p, other_side(at[0] + (at[2] - at[0]) * along[k], side), at[1] + (at[3] - at[1]) * along[k], high[k], level[k]);
            if (k == 0 || k == 3) now[k].normal = unit(plus(now[k].normal, vec(side ? 0.4f : -0.4f, k ? -0.6f : 0.6f, 0), 1));
        }
        for (int k = 0; i && k < RINGS - 1; ++k) put_quad(to, last[k], now[k], now[k + 1], last[k + 1]);
        memcpy(last, now, sizeof last);
    }
}

/* The light ring around the horizon, and the tube below it. */
static void add_horizon_trim(Verts *to, const Panel *p)
{
    enum { SIDES = 80 };
    const float x = HORIZON[0], y = HORIZON[1], base = 0.0022f;
    static const float shape[5][2] = {{81.5f, 0.0022f}, {83, 0.0042f}, {87, 0.0048f}, {92, 0.0042f}, {94, 0.0022f}};
    static const float slope[5] = {0.7f, 0.5f, 0, -0.5f, -0.8f};
    Vert last[5];
    for (int i = 0; i <= SIDES; ++i) {
        float t = 2 * SDL_PI_F * (float)i / SIDES, cx = cosf(t), cy = sinf(t);
        Vert now[5];
        for (int k = 0; k < 5; ++k) {
            now[k] = own_vert(p, x + cx * shape[k][0], y + cy * shape[k][0], shape[k][1], 0.52f * (1 + 0.55f * slope[k] * cy));
            now[k].normal = unit(plus(now[k].normal, vec(cx, -cy, 0), -slope[k]));
        }
        for (int k = 0; i && k < 4; ++k) put_quad(to, last[k], now[k], now[k + 1], last[k + 1]);
        memcpy(last, now, sizeof last);
    }
    add_strip(to, p, (Rect){559, 832, 619, 849}, base, 0.45f);
}

/* The ball in the tube shows slip, from -1 to 1 for its ends. It does not move
 * in the game. */
static void add_slip_ball(Verts *to, const Panel *p, float slip)
{
    const float x = HORIZON[0] + SLIP_WAY * slip;
    Vert before[4];
    for (int i = 0; i <= 24; ++i) {
        float t = 2 * SDL_PI_F * (float)i / 24;
        Vert now[4];
        for (int k = 0; k < 4; ++k) {
            float up = (float)k / 3 * SDL_PI_F / 2, r = 7.5f * cosf(up), light = 0.07f + 0.16f * sinf(up) - 0.06f * cosf(up) * sinf(t);
            now[k] = own_vert(p, x + r * cosf(t), 840.5f + r * sinf(t), 0.0026f + 0.0035f * sinf(up), light);
        }
        for (int k = 0; i && k < 3; ++k) put_quad(to, before[k], now[k], now[k + 1], before[k + 1]);
        memcpy(before, now, sizeof before);
    }
}

/* The edge of a plate shines a little. */
static void add_plate_edge(Verts *to, const Panel *p, int which)
{
    const float (*at)[2] = PLATES[which].at, level = PLATES[which].level;
    int count = 0;
    while (count < 8 && at[count][0] > 0) ++count;
    for (int i = 0; i < count; ++i) {
        const float *a = at[i], *b = at[(i + 1) % count];
        float dx = b[0] - a[0], dy = b[1] - a[1], far = hypotf(dx, dy), nx = -dy / far, ny = dx / far;     /* inside */
        float light = 1.05f + 0.45f * ny + 0.1f * nx;
        const float wide[3] = {0, 1, 2.6f}, high[3] = {0.0001f, 0.0008f, 0.0001f};
        for (int k = 0; k < 2; ++k)
            put_quad(to, own_vert(p, a[0] + nx * wide[k], a[1] + ny * wide[k], high[k], level * (k ? 2 - light : light)),
                     own_vert(p, b[0] + nx * wide[k], b[1] + ny * wide[k], high[k], level * (k ? 2 - light : light)),
                     own_vert(p, b[0] + nx * wide[k + 1], b[1] + ny * wide[k + 1], high[k + 1], level * (k ? 2 - light : light)),
                     own_vert(p, a[0] + nx * wide[k + 1], a[1] + ny * wide[k + 1], high[k + 1], level * (k ? 2 - light : light)));
    }
}

/* All pixels of a KIND, joined to rectangles. */
static void add_sheet(Verts *to, const Panel *p, int kind, float level)
{
    typedef struct { int x0, x1, y; } Run;
    const int w = ART_WIDTH, h = p->rows;
    int open = 0;
    Run *runs = malloc(2 * (size_t)(w + 1) * sizeof *runs), *next = runs + w + 1;
    if (!runs) {
        to->full = true;
        return;
    }
    for (int y = 0; y <= h; ++y) {
        int count = 0, old = 0;
        for (int x = 0; y < h && x < w;) {
            if (p->solid[y * w + x] != kind) { ++x; continue; }
            Run run = {.x0 = x, .y = y};
            while (x < w && p->solid[y * w + x] == kind) ++x;
            run.x1 = x;
            next[count++] = run;
        }
        for (int i = 0; i <= count; ++i) {
            for (; old < open && (i == count || runs[old].x0 <= next[i].x0); ++old) {
                Run r = runs[old];
                if (i < count && y != FOLD && r.x0 == next[i].x0 && r.x1 == next[i].x1) {
                    next[i].y = r.y;
                    continue;
                }
                float x0 = (float)r.x0, x1 = (float)r.x1, y0 = (float)r.y, y1 = (float)y;
                put_quad(to, own_vert(p, x0, y0, 0, level), own_vert(p, x1, y0, 0, level),
                         own_vert(p, x1, y1, 0, level), own_vert(p, x0, y1, 0, level));
            }
        }
        Run *swap = runs;
        runs = next;
        next = swap;
        open = count;
    }
    free(runs < next ? runs : next);
}

/* From the edges back: the frame of the HUD is a few cm thick, and the shield
 * goes on along the line of sight, so that it hides nothing more. */
static Vec3 behind(const Panel *p, float x, float y)
{
    Vec3 at = on_panel(p, x, y, 0);
    if (y > FOLD) return on_panel(p, x, y, -0.05f);
    float times = y < HUD_END ? 1.05f : 1.27f;
    return vec(at.x * times, at.y * times, at.z * times);
}

static int upload(GlView *v, unsigned vbo, Verts *from)
{
    v->gl.BindBuffer(GL_ARRAY_BUFFER, vbo);
    v->gl.BufferData(GL_ARRAY_BUFFER, from->count * (ptrdiff_t)sizeof *from->data, from->data,
                     GL_STATIC_DRAW);
    int count = from->full ? 0 : from->count;
    free(from->data);
    return count;
}

static void build_panel(GlView *v)
{
    struct CockpitGl *c = v->cockpit;
    Verts to = {0};
    Panel p = {.c = c, .art = (float)c->width / ART_WIDTH, .size = DISTANCE / (float)c->focal * (float)c->width / ART_WIDTH,
               .shift = cockpit_art_shift(c->width)};
    const float bottom = from_row(&p, (float)c->height);
    p.rows = (int)bottom;
    unsigned char *solid = calloc(ART_WIDTH, (size_t)p.rows);
    c->panel_verts = c->glass_verts = 0;
    if (!solid) return;
    for (int y = HUD_END; y < p.rows; ++y) for (int x = 0; x < ART_WIDTH; ++x) {
        const float ax = (float)x + 0.5f, ay = (float)y + 0.5f;
        if (ay < top_of(ax) || in_dial(ax, ay)) continue;
        int kind = 1;
        for (int k = 0; kind == 1 && k < (int)SDL_arraysize(PLATES); ++k) if (in_plate(k, ax, ay)) kind = 2 + k;
        solid[y * ART_WIDTH + x] = (unsigned char)kind;
    }
    p.solid = solid;
    add_sheet(&to, &p, 1, 0.25f);
    for (int i = 0; i < (int)SDL_arraysize(PLATES); ++i) {
        add_sheet(&to, &p, 2 + i, PLATES[i].level);
        add_plate_edge(&to, &p, i);
    }
    for (int side = 0; side < 2; ++side) {
        add_striped_plate(&to, &p, side);
        add_beam(&to, &p, side);
    }
    for (size_t i = 0; i < SDL_arraysize(HOUSINGS); ++i) add_housing(&to, &p, &HOUSINGS[i]);
    add_horizon_trim(&to, &p);
    add_hud_frame(&to, &p);
    add_strip(&to, &p, (Rect){161, 892, 318, 914}, 0, 0.30f);
    add_strip(&to, &p, (Rect){26, 995, 455, 1017}, 0, 0.30f);
    for (size_t i = 0; i < SDL_arraysize(SCREWS); ++i) add_screw(&to, &p, SCREWS[i][0], SCREWS[i][1], 5, 0);
    for (int i = 0; i < (int)SDL_arraysize(DIALS); ++i) add_dial(&to, &p, i);
    add_flaps(&to, &p);
    for (size_t i = 0; i < SDL_arraysize(PUSHES); ++i) add_push(&to, &p, PUSHES[i][0], PUSHES[i][1]);
    add_reset(&to, &p);
    add_screen(&to, &p);
    for (size_t i = 0; i < SDL_arraysize(WHEELS); ++i) add_wheel(&to, &p, WHEELS[i]);
    for (size_t i = 0; i < SDL_arraysize(GRIPS); ++i)
        add_grip(&to, &p, GRIPS[i].x, GRIPS[i].y, GRIPS[i].r, GRIPS[i].flutes);
    add_surroundings(&to, &p);
    /* What holds the panel. */
    Vec3 low = on_panel(&p, 0, bottom, -0.03f);
    for (int s = -1; s <= 1; s += 2)
        flat(&to, vec((float)s * 0.27f, SILL - 0.02f, 0.785f), vec((float)s * 0.43f, SILL - 0.02f, 0.785f),
             vec((float)s * 0.44f, low.y - 0.05f, low.z + 0.026f), vec((float)s * 0.27f, low.y - 0.05f, low.z + 0.026f),
             grey(0.22f));
    flat(&to, vec(-0.31f, low.y, low.z), vec(0.31f, low.y, low.z), vec(0.31f, low.y - 0.02f, 0.9f),
         vec(-0.31f, low.y - 0.02f, 0.9f), grey(0.18f));
    const int before = to.count;
    Vert corner[6];             /* black, without a picture */
    for (int i = 0; i < 6; ++i) {
        corner[i] = art_vert(&p, GLASS_AT[i][0], GLASS_AT[i][1], 0, 0);
        corner[i].u = -2;
    }
    for (int i = 1; c->glass && i < 5; ++i) put(&to, corner[0]), put(&to, corner[i]), put(&to, corner[i + 1]);
    int all = upload(v, c->panel_vbo, &to);
    c->panel_verts = all ? before : 0;
    c->glass_verts = all ? all - before : 0;
    free(solid);
}

/* ---- Needles --------------------------------------------------------------- */

/* The game takes a step in 50 ms. A little more, as steps can be late. */
static float turned(const struct CockpitGl *c)
{
    return fminf(1, (float)(SDL_GetTicksNS() - c->turned) / 60e6f);
}

static Vec3 of_picture(uint32_t rgb)
{
    return vec((float)(rgb & 255) / 255, (float)(rgb >> 8 & 255) / 255, (float)(rgb >> 16 & 255) / 255);
}

/* Before take_needles, which starts the time again. */
static void take_held(struct CockpitGl *c, const GlPanel *panel)
{
    float part = turned(c);
    for (int i = 0; panel->controls && i < VR_CONTROLS; ++i) {
        float now = SDL_clamp((float)panel->controls[i] / 127, -1.0f, 1.0f);
        float at = panel->still ? now : c->held[i] + part * c->held_by[i];
        c->held[i] = at;
        c->held_by[i] = now - at;
    }
}

static void take_drums(struct CockpitGl *c, const GlPanel *panel)
{
    float part = turned(c);
    for (int i = 0; panel->drums && i < VR_DRUMS; ++i) {
        float now = (float)SDL_clamp(panel->drums[i], 0, 999999) / (i <= DRUM_FUEL ? 10 : 1), at = c->drums[i] + part * c->drums_by[i];
        float by = remainderf(now - at, 100000);
        /* One that jumps does not turn for long. */
        if (!c->counted || panel->still || fabsf(by) > 1000) at = now, by = 0;
        c->drums[i] = at;
        c->drums_by[i] = by;
    }
    c->counted = panel->drums != NULL;
}

/* The ball rolls to where the force that carries the airplane comes from: to the
 * right if that pushes to the left. In the liquid it takes a while. */
static void take_slip(struct CockpitGl *c, const GlPanel *panel)
{
    /* The end of the tube is at 12 degrees, about what a full pedal gives. With
     * less than a quarter of gravity the ball would only jump about. */
    const float end = 0.21f, least = 204, pace = 0.25f;
    float to = -(float)panel->horizon[HORIZON_RIGHT] / SDL_max((float)panel->horizon[HORIZON_UP], least) / end;
    float at = c->slip + turned(c) * c->slip_by, by = pace * (SDL_clamp(to, -1.0f, 1.0f) - at);
    if (!c->horizon) at = SDL_clamp(to, -1.0f, 1.0f), by = 0;
    c->slip = panel->still ? at + by : at;
    c->slip_by = panel->still ? 0 : by;
}

static void take_horizon(struct CockpitGl *c, const GlPanel *panel)
{
    bool known = panel->horizon && panel->horizon[0];
    if (known) {
        take_slip(c, panel);
        const float unit_angle = 2 * SDL_PI_F / 65536;
        float part = turned(c), pitch = (float)panel->horizon[1] * unit_angle;
        float roll = (float)panel->horizon[2] * unit_angle;
        c->pitch += part * c->pitch_by;
        c->roll += part * c->roll_by;
        c->pitch_by = pitch - c->pitch;
        c->roll_by = remainderf(roll - c->roll, 2 * SDL_PI_F);
        c->heading = c->horizon && !panel->still ? remainderf(c->heading + part * c->heading_by, 2 * SDL_PI_F)
                                                 : (float)panel->horizon[3] * unit_angle;
        c->heading_by = remainderf((float)panel->horizon[3] * unit_angle - c->heading, 2 * SDL_PI_F);
        /* Straight up or down the roll jumps by half a turn. */
        if (!c->horizon || panel->still || fabsf(c->roll_by) > SDL_PI_F / 2) {
            c->pitch = pitch, c->roll = roll;
            c->pitch_by = c->roll_by = 0;
        }
        c->sky = of_picture(panel->sky);
        c->ground = of_picture(panel->ground);
    }
    c->horizon = known;
}

static void take_contacts(struct CockpitGl *c, const GlPanel *panel)
{
    struct vr_contact old[VR_CONTACTS];
    float at[VR_CONTACTS][2], part = turned(c);
    memcpy(old, c->contacts, sizeof old);
    for (int i = 0; i < VR_CONTACTS; ++i) for (int k = 0; k < 2; ++k)
        at[i][k] = c->contact_from[i][k] + part * c->contact_by[i][k];
    memset(c->contacts, 0, sizeof c->contacts);
    for (int i = 0; panel->contacts && i < VR_CONTACTS; ++i) {
        const struct vr_contact *n = &panel->contacts[i];
        const float now[2] = {(float)n->angle * 2 * SDL_PI_F / 65536, fminf((float)n->far / 256, 1)};
        int k = 0;
        c->contacts[i] = *n;
        while (k < VR_CONTACTS && !(old[k].far && old[k].id == n->id)) ++k;
        /* One that was not there does not turn. */
        const float *from = k < VR_CONTACTS && !panel->still ? at[k] : now;
        c->contact_from[i][0] = from[0];
        c->contact_from[i][1] = from[1];
        c->contact_by[i][0] = remainderf(now[0] - from[0], 2 * SDL_PI_F);
        c->contact_by[i][1] = now[1] - from[1];
    }
    for (int i = 0; i < 2; ++i) c->contact_colour[i] = of_picture(panel->contact_colour[i]);
}

static void take_needles(struct CockpitGl *c, const GlPanel *panel)
{
    float part = turned(c);
    for (int i = 0; i < panel->needle_count; ++i) {
        const struct vr_needle *n = &panel->needles[i], *old = &c->needles[i];
        float angle = atan2f(n->dy, n->dx), from = c->from[i] + part * c->by[i];
        /* One that was not there does not turn. */
        if (i >= c->needle_count || !old->length || old->x != n->x || old->y != n->y) from = angle;
        c->from[i] = from;
        if (panel->still) c->from[i] = from = angle;
        c->by[i] = remainderf(angle - from, 2 * SDL_PI_F);
        c->needles[i] = *n;
    }
    c->needle_count = panel->needle_count;
    c->turned = SDL_GetTicksNS();
    c->needle_colour = of_picture(panel->needle_colour);
}

/* How far below the panel the instrument at a place is, in metres. */
static float dial_height(float x, float y)
{
    for (size_t i = 0; i < SDL_arraysize(DIALS); ++i)
        if (hypotf(x - DIALS[i].x, y - DIALS[i].y) < DIALS[i].r) return -DIALS[i].depth / 1000;
    return 0;
}

/* A needle has a ridge, gets thin at the end, and turns on a cap. */
static void add_needle(Verts *to, const Panel *p, const struct vr_needle *n, float angle, Vec3 colour)
{
    float cx = (float)n->x / p->art, cy = from_row(p, (float)n->y), dx = cosf(angle), dy = sinf(angle);
    float near = (float)n->inner / p->art, far = (float)n->length / p->art;
    float low = dial_height(cx, cy) + 0.0015f, high = low + 0.0008f;
    float wide = fminf(2.6f, 1.6f + far / 60), thin = 1.0f;
    Vert v[6];
    for (int i = 0; i < 6; ++i) {
        float along = i < 3 ? near : far, side = (float)(i % 3 - 1) * (i < 3 ? wide : thin);
        v[i] = art_vert(p, cx + dx * along - dy * side, cy + dy * along + dx * side,
                        i % 3 == 1 ? high : low, 1);
        v[i].u = -2;
        v[i].colour = colour;
    }
    put_quad(to, v[0], v[3], v[4], v[1]);
    for (int i = 0; i < 6; ++i) v[i].colour = vec(colour.x * 0.88f, colour.y * 0.88f, colour.z * 0.88f);
    put_quad(to, v[1], v[4], v[5], v[2]);
    if (n->inner) return;
    enum { SIDES = 16 };
    float r = fminf(7, 3 + far / 16);
    Vert middle = art_vert(p, cx, cy, high + 0.001f, 1), last = middle;
    middle.u = -2, middle.colour = grey(0.16f);
    for (int i = 0; i <= SIDES; ++i) {
        float t = 2 * SDL_PI_F * (float)i / SIDES;
        Vert now = art_vert(p, cx + r * cosf(t), cy + r * sinf(t), high + 0.0002f, 1);
        now.u = -2, now.colour = grey(0.09f);
        if (i) put(to, middle), put(to, last), put(to, now);
        last = now;
    }
}

/* ---- Levers and knobs ------------------------------------------------------ */

/* Where it is on the way to its position. */
static float position(const struct CockpitGl *c, int which)
{
    float left = 1 - fminf(1, (float)(SDL_GetTicksNS() - c->moved[which]) / 100e6f);
    float at = SDL_max(c->switches[which], 0);
    return at + (c->moved_from[which] - at) * left * left;
}

static void take_switches(struct CockpitGl *c, const GlPanel *panel)
{
    for (int i = 0; panel->switches && i < VR_SWITCHES; ++i) {
        if (panel->switches[i] == c->switches[i] && !panel->still) continue;
        c->moved_from[i] = panel->still ? panel->switches[i] : position(c, i);
        c->moved[i] = SDL_GetTicksNS();
        c->switches[i] = panel->switches[i];
    }
}

static void add_lever(Verts *to, const Panel *p, const struct control *c, float at)
{
    /* Two positions, with the lever upright between them. */
    float angle = c->first * SDL_PI_F / 180, tilt = (c->which < 0 ? 1 : 1 - 2 * at) * 0.58f;
    float r = c->radius * p->size, big = c->radius / 13, far = 0.0125f * big;
    float side = far * sinf(tilt) / p->size;
#define UP(H) on_panel(p, c->x, c->y, H)
    Vec3 tip = on_panel(p, c->x + side * sinf(angle), c->y - side * cosf(angle), 0.004f + far * cosf(tilt));
    cone(to, UP(0), UP(0.0008f), r * 1.25f, r * 1.2f, 24, grey(0.30f));
    cone(to, UP(0.0008f), UP(0.0042f), r, r * 0.94f, 6, grey(0.62f));
    cone(to, UP(0.0042f), UP(0.0075f), r * 0.62f, r * 0.52f, 20, grey(0.50f));
    cone(to, UP(0.0060f), tip, 0.0019f * big, 0.0031f * big, 14, grey(0.80f));
    Vec3 end = plus(tip, unit(plus(tip, UP(0.006f), -1)), 0.0016f * big);
    cone(to, tip, end, 0.0031f * big, 0.0016f * big, 14, grey(0.86f));
}

static void add_turned_text(Verts *to, const Panel *p, const char *text, float x, float y, float turn, float wide,
                            float high, float half, float height, Vec3 colour);

static void add_knob(Verts *to, const Panel *p, const struct control *c, float at)
{
    enum { SIDES = 32 };
    float angle = (c->first + c->step * at) * SDL_PI_F / 180, r = c->radius * p->size;
    float dx = sinf(angle), dy = -cosf(angle);
    bool release = c->which == SWITCH_RELEASE_MODE;
    cone(to, UP(0), UP(0.003f), r * 1.08f, r * 1.02f, SIDES, grey(0.34f));
    cone(to, UP(0.003f), UP(0.007f), r * 0.96f, r * 0.88f, SIDES, grey(0.66f));
    /* The pointer goes over the knob: tail, waist, tip. */
    const float wide[3] = {0.44f, 0.50f, 0.17f}, along[3] = {-0.86f, 0.1f, 0.97f};
    const float high = release || c->radius < 25 ? 0.009f : 0.012f;
    Vec3 low[6], top[6];
    for (int i = 0; i < 6; ++i) {
        int k = i < 3 ? i : 5 - i;
        float s = i < 3 ? wide[k] : -wide[k], a = along[k], less = 0.9f;
        low[i] = on_panel(p, c->x + (dx * a - dy * s) * c->radius, c->y + (dy * a + dx * s) * c->radius, 0.006f);
        top[i] = on_panel(p, c->x + (dx * a - dy * s) * c->radius * less,
                          c->y + (dy * a + dx * s) * c->radius * less, high);
    }
    for (int i = 0; i < 6; ++i) flat(to, low[i], low[(i + 1) % 6], top[(i + 1) % 6], top[i], grey(0.72f));
    flat(to, top[0], top[1], top[4], top[5], grey(0.86f));
    flat(to, top[1], top[2], top[3], top[4], grey(0.86f));
    /* A line on it. */
    Vec3 mark[4];
    for (int i = 0; i < 4; ++i) {
        float a = i == 0 || i == 3 ? 0.36f : 0.84f, s = i < 2 ? 0.045f : -0.045f;
        mark[i] = on_panel(p, c->x + (dx * a - dy * s) * c->radius, c->y + (dy * a + dx * s) * c->radius,
                           high + 0.0003f);
    }
    flat(to, mark[0], mark[1], mark[2], mark[3], c->which < 0 ? vec(0.6f, 0.05f, 0.04f) : grey(0.08f));
    if (!release) return;
    /* PUSH TO JET. */
    const float s = JETTISON * 0.93f, day = p->c->needle_colour.x;
    cone(to, UP(0.007f), UP(0.0132f), JETTISON * p->size, s * p->size, SIDES, grey(0.70f));
    Vert middle = own_colour(p, c->x, c->y, 0.0135f, RED_GLASS[1]), last = middle;
    for (int i = 0; i <= SIDES; ++i) {
        float t = 2 * SDL_PI_F * (float)i / SIDES;
        Vert now = own_colour(p, c->x + s * 0.93f * cosf(t), c->y + s * 0.93f * sinf(t), 0.0135f, RED_GLASS[1]);
        if (i) put(to, middle), put(to, last), put(to, now);
        last = now;
    }
    static const char *const words[3] = {"PUSH", "TO", "JET"};
    for (int i = 0; i < 3; ++i) {
        const float down = 9 * (float)(i - 1);
        add_turned_text(to, p, words[i], c->x - dx * down, c->y - dy * down, angle, 5.4f, 6, 0.5f, 0.0137f, grey(day));
    }
#undef UP
}

/* ---- Horizon --------------------------------------------------------------- */

typedef struct {
    Verts *to;
    const Panel *p;
    float right[2], up[2];      /* of the ball, in the art */
    float moved;                /* the horizon is so far below the middle, in the art */
} Ball;

/* On the ball, from its middle: a dome in the ring. */
static Vert ball_vert(const Ball *b, float across, float along, float above, Vec3 colour)
{
    float far = SDL_min((across * across + along * along) / (HORIZON[2] * HORIZON[2]), 1);
    float dx = b->right[0] * across + b->up[0] * along, dy = b->right[1] * across + b->up[1] * along;
    Vert v = art_vert(b->p, HORIZON[0] + dx, HORIZON[1] + dy, -0.0022f - 0.0043f * far + above, 1);
    v.u = -2;
    v.colour = plus(vec(0, 0, 0), colour, 1 - 0.30f * far * far);
    v.normal = unit(plus(v.normal, vec(dx, -dy, 0), 0.9f / HORIZON[2]));
    return v;
}

/* From one height to another, as wide as the ball. */
static void add_side(const Ball *b, float from, float to, Vec3 colour)
{
    enum { ROWS = 14, COLUMNS = 16 };
    const float r = HORIZON[2];
    from = SDL_clamp(from, -r, r), to = SDL_clamp(to, -r, r);
    if (to - from < 0.01f) return;
    Vert last[COLUMNS + 1], now[COLUMNS + 1];
    for (int i = 0; i <= ROWS; ++i) {
        /* Closer rows at the ends keep the outline round. */
        float a = asinf(from / r), e = asinf(to / r), y = r * sinf(a + (e - a) * (float)i / ROWS);
        float half = sqrtf(fmaxf(r * r - y * y, 0));
        for (int k = 0; k <= COLUMNS; ++k) {
            now[k] = ball_vert(b, half * (2 * (float)k / COLUMNS - 1), y, 0, colour);
            if (i && k) put_quad(b->to, last[k - 1], last[k], now[k], now[k - 1]);
        }
        memcpy(last, now, sizeof last);
    }
}

/* A line that turns with the ball. Heights are from the horizon. */
static void add_mark(const Ball *b, float x0, float y0, float x1, float y1, float wide, Vec3 colour)
{
    float r = HORIZON[2] - 0.5f, dx = x1 - x0, dy = y1 - y0, first = 0, last = 1;
    y0 -= b->moved;
    /* The part of it on the ball. */
    float a = dx * dx + dy * dy, half = x0 * dx + y0 * dy, inside = half * half - a * (x0 * x0 + y0 * y0 - r * r);
    if (inside <= 0) return;
    first = fmaxf(first, (-half - sqrtf(inside)) / a), last = fminf(last, (-half + sqrtf(inside)) / a);
    if (first >= last) return;
    float long_ = sqrtf(a), sx = -dy / long_ * wide / 2, sy = dx / long_ * wide / 2;
    int parts_ = 1 + (int)((last - first) * long_ / 5);
    Vert before[2];
    for (int i = 0; i <= parts_; ++i) {
        float t = first + (last - first) * (float)i / (float)parts_, x = x0 + dx * t, y = y0 + dy * t;
        Vert now[2] = {ball_vert(b, x + sx, y + sy, 0.0004f, colour), ball_vert(b, x - sx, y - sy, 0.0004f, colour)};
        if (i) put_quad(b->to, before[0], now[0], now[1], before[1]);
        memcpy(before, now, sizeof before);
    }
}

/* A flat ring or a part of it. */
static void add_ring(Verts *to, const Panel *p, float from, float till, float r0, float r1, float h0, float h1,
                     Vec3 colour)
{
    int count = SDL_max(1, (int)((till - from) * 10));
    Vert last[2];
    for (int i = 0; i <= count; ++i) {
        float t = from + (till - from) * (float)i / (float)count, x = cosf(t), y = sinf(t);
        Vert now[2] = {art_vert(p, HORIZON[0] + r0 * x, HORIZON[1] + r0 * y, h0, 1),
                       art_vert(p, HORIZON[0] + r1 * x, HORIZON[1] + r1 * y, h1, 1)};
        for (int k = 0; k < 2; ++k) {
            now[k].u = -2;
            now[k].colour = plus(vec(0, 0, 0), colour, k ? 0.80f : 1);
        }
        if (i) put_quad(to, last[0], last[1], now[1], now[0]);
        memcpy(last, now, sizeof last);
    }
}

/* A bar of the airplane before the ball, with sides. */
static void add_bar(Verts *to, const Panel *p, const float a[2], const float b[2], float flip, Vec3 colour)
{
    const float low = -0.0016f, high = -0.0005f, wide = 1.1f;
    float dx = (b[0] - a[0]) * flip, dy = b[1] - a[1], far = hypotf(dx, dy);
    float ex = dx / far * wide, ey = dy / far * wide;
    Vert v[2][4];
    for (int k = 0; k < 2; ++k) for (int i = 0; i < 4; ++i) {
        const float *at = i < 2 ? a : b;
        float end = i < 2 ? -0.7f : 0.7f, side = i == 0 || i == 3 ? 1.0f : -1.0f;
        v[k][i] = art_vert(p, HORIZON[0] + at[0] * flip + ex * end - ey * side,
                           HORIZON[1] + at[1] + ey * end + ex * side, k ? high : low, 1);
        v[k][i].u = -2;
        v[k][i].colour = plus(vec(0, 0, 0), colour, k ? 1 : 0.55f);
    }
    put_quad(to, v[1][0], v[1][1], v[1][2], v[1][3]);
    for (int i = 0; i < 4; ++i) {
        Vert q[4] = {v[1][i], v[1][(i + 1) % 4], v[0][(i + 1) % 4], v[0][i]};
        for (int k = 0; k < 2; ++k) q[k].colour = plus(vec(0, 0, 0), colour, 0.6f);
        put_quad(to, q[0], q[1], q[2], q[3]);
    }
}

static void add_horizon(Verts *to, const Panel *p, const struct CockpitGl *c)
{
    const float r = HORIZON[2], ring = HORIZON[3], ten = r * 10 / 45, part = turned(c);
    const float roll = c->roll + part * c->roll_by, pitch = c->pitch + part * c->pitch_by;
    const float day = c->needle_colour.x;
    const Vec3 white = c->needle_colour, black = by_day(grey(0.13f), day);
    Ball b = {to, p, {cosf(roll), sinf(roll)}, {sinf(roll), -cosf(roll)}, r * pitch / (SDL_PI_F / 4)};
    add_side(&b, -b.moved, r, c->sky);
    add_side(&b, -r, -b.moved, c->ground);
    for (int s = -1; s <= 1; s += 2) {
        Vec3 colour = s > 0 ? white : black;
        add_mark(&b, 0, 0, 0, (float)s * 9 * ten, 1.1f, colour);
        for (int i = 1; i <= 9; ++i) {
            float wide = i > 6 ? 2 : i % 3 ? 3.5f : s > 0 ? 7 : i == 3 ? 46 : 7, y = (float)(s * i) * ten;
            add_mark(&b, -wide, y, wide, y, 1.1f, colour);
        }
        add_mark(&b, (float)s * 11, 0, (float)s * 50, -37, 1.1f, black);
    }
    /* The ring only rolls. */
    add_ring(to, p, roll + SDL_PI_F, roll + 2 * SDL_PI_F, r + 0.8f, ring + 0.5f, -0.0060f, -0.0070f, c->sky);
    add_ring(to, p, roll, roll + SDL_PI_F, r + 0.8f, ring + 0.5f, -0.0060f, -0.0070f, c->ground);
    add_ring(to, p, 0, 2 * SDL_PI_F, r - 0.6f, r + 0.9f, -0.0057f, -0.0057f, by_day(grey(0.80f), day));
    /* Marks at 0, 30, 60, 70 and 90 degrees stay. */
    static const float at[] = {0, 30, 60, 72, 108, 120, 150, 180, 210, 240, 252, 288, 300, 330};
    for (size_t i = 0; i < SDL_arraysize(at); ++i) {
        float t = (at[i] - 90) * SDL_PI_F / 180, half = 0.5f / ring;
        add_ring(to, p, t - half, t + half, ring - 8, ring - 0.5f, -0.0063f, -0.0067f, by_day(grey(0.88f), day));
    }
    static const float wing[][2] = {{0, 0}, {9, 9.5f}, {17, 1}, {41, 1}, {41, -8}, {78, -14}, {41, 8}, {78, 14.5f}};
    static const unsigned char bars[][2] = {{0, 1}, {1, 2}, {2, 3}, {4, 6}, {4, 5}, {6, 7}};
    for (int s = -1; s <= 1; s += 2)
        for (size_t i = 0; i < SDL_arraysize(bars); ++i)
            add_bar(to, p, wing[bars[i][0]], wing[bars[i][1]], (float)s, white);
}

/* ---- Counters -------------------------------------------------------------- */

/* The middle of the first digit of each window; the next is 14 to the right. */
static const struct { float x, y; int which, first, count; } WINDOWS[] = {
    {768.7f, 806, DRUM_ALTITUDE, 4, 5}, {1015, 1118, DRUM_FUEL, 4, 5},
    {347.7f, 914.5f, DRUM_ROUNDS, 3, 4}, {505.3f, 1158, DRUM_CHAFF, 2, 3},
    {645.8f, 1158, DRUM_FLARES, 2, 3}, {41, 1110.5f, DRUM_RIPPLE, 1, 1}, {67, 1110.5f, DRUM_RIPPLE, 0, 1},
    {429, 1110.5f, DRUM_INTERVAL, 1, 1}, {455, 1110.5f, DRUM_INTERVAL, 0, 1},
    {583, 1165, DRUM_RELEASE, 1, 1}, {609, 1165, DRUM_RELEASE, 0, 1},
};
/* Half of a window, and from one digit to the next one below. */
static const float WINDOW_WIDE = 6, WINDOW_HIGH = 8.2f, NEXT_DIGIT = 17;

/* Strokes from place to place, x and y from the middle, as the game's digits
 * look. */
static const signed char DIGITS[10][36] = {
#define END 99, 99
#define UP 98, 98
    {-3,-6, 3,-6, 4,-4, 4,4, 3,6, -3,6, -4,4, -4,-4, -3,-6, END},
    {-2,-4, 0,-6, 0,6, UP, -2,6, 2,6, END},
    {-4,-4, -3,-6, 3,-6, 4,-4, 4,-2, -4,4, -4,6, 4,6, END},
    {-4,-4, -3,-6, 3,-6, 4,-4, 4,-2, 2,0, -1,0, UP, 2,0, 4,2, 4,4, 3,6, -3,6, -4,4, END},
    {2,6, 2,-6, -4,2, 4,2, END},
    {4,-6, -4,-6, -4,-1, 2,-1, 4,1, 4,4, 3,6, -3,6, -4,4, END},
    {4,-5, 2,-6, -2,-6, -4,-4, -4,4, -3,6, 3,6, 4,4, 4,1, 3,-1, -4,-1, END},
    {-4,-6, 4,-6, 4,-4, -1,2, -1,6, END},
    {3,0, 4,-2, 4,-4, 3,-6, -3,-6, -4,-4, -4,-2, -3,0, 3,0, 4,2, 4,4, 3,6, -3,6, -4,4, -4,2, -3,0, END},
    {-4,5, -2,6, 2,6, 4,4, 4,-4, 3,-6, -3,-6, -4,-4, -4,-1, -3,1, 4,1, END},
#undef END
#undef UP
};

/* On a drum: it stands out in the middle of its window. */
static Vert drum_vert(const Panel *p, float x, float y, float dy, float base, Vec3 colour)
{
    float t = dy / WINDOW_HIGH;
    Vert v = art_vert(p, x, y + dy, base + 0.0010f - 0.0009f * t * t, 1);
    v.u = -2;
    v.colour = plus(vec(0, 0, 0), colour, 1 - (t > 0 ? 0.50f : 0.28f) * t * t);
    v.normal = unit(plus(v.normal, vec(0, 1, 0), -0.8f * t));
    return v;
}

static void add_digit(Verts *to, const Panel *p, float x, float y, float base, int digit, float down, Vec3 colour)
{
    const signed char *at = DIGITS[digit];
    const float wide = 0.62f;
    for (; at[0] != 99 && at[2] != 99; at += 2) {
        if (at[0] == 98 || at[2] == 98) continue;
        float x0 = at[0], y0 = (float)at[1] + down, dx = at[2] - x0, dy = (float)at[3] + down - y0;
        float first = 0, last = 1, far = hypotf(dx, dy);
        for (int s = -1; s <= 1; s += 2) {
            /* Only what is in the window. */
            float a = (float)s * y0 - WINDOW_HIGH, b = (float)s * dy;
            if (b > 0) last = fminf(last, -a / b);
            else if (b < 0) first = fmaxf(first, -a / b);
            else if (a > 0) last = -1;
        }
        if (first >= last) continue;
        float ex = dx / far * wide, ey = dy / far * wide;
        int count = 1 + (int)(fabsf(dy) * (last - first) / 3);
        Vert before[2];
        for (int i = 0; i <= count; ++i) {
            float t = first + (last - first) * (float)i / (float)count;
            /* Strokes overlap a little at the corners. */
            float more = i == 0 ? -0.5f : i == count ? 0.5f : 0, cx = x + x0 + dx * t + ex * more;
            float cy = SDL_clamp(y0 + dy * t + ey * more, -WINDOW_HIGH, WINDOW_HIGH);
            Vert now[2] = {drum_vert(p, cx - ey, y, cy + ex, base + 0.0002f, colour),
                           drum_vert(p, cx + ey, y, cy - ex, base + 0.0002f, colour)};
            if (i) put_quad(to, before[0], now[0], now[1], before[1]);
            memcpy(before, now, sizeof before);
        }
    }
}

/* A bar of the frame of a window, between two corners. */
static void add_rail(Verts *to, const Panel *p, float x0, float y0, float x1, float y1, float base, float level)
{
    Vert low[4], high[4];
    const float at[4][2] = {{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}};
    for (int i = 0; i < 4; ++i) {
        low[i] = art_vert(p, at[i][0], at[i][1], base, level * 0.55f);
        high[i] = art_vert(p, at[i][0], at[i][1], base + 0.0013f, level);
        low[i].u = high[i].u = -2;
    }
    put_quad(to, high[0], high[1], high[2], high[3]);
    for (int i = 0; i < 4; ++i) put_quad(to, low[i], low[(i + 1) % 4], high[(i + 1) % 4], high[i]);
}

static void add_counters(Verts *to, const Panel *p, const struct CockpitGl *c)
{
    enum { ROWS = 6 };
    const float day = c->needle_colour.x;
    for (size_t i = 0; i < SDL_arraysize(WINDOWS); ++i) {
        float x = WINDOWS[i].x, y = WINDOWS[i].y, base = dial_height(x, y);
        float value = c->drums[WINDOWS[i].which] + turned(c) * c->drums_by[WINDOWS[i].which];
        value = fmodf(value + 100000, 100000);
        float right = x + 14 * (float)(WINDOWS[i].count - 1) + 7, high = WINDOW_HIGH;
        add_rail(to, p, x - 9, y - high - 2, right + 2, y - high, base, by_day(grey(0.36f), day).x);
        add_rail(to, p, x - 9, y + high, right + 2, y + high + 2, base, by_day(grey(0.62f), day).x);
        add_rail(to, p, x - 9, y - high, x - 6, y + high, base, by_day(grey(0.46f), day).x);
        add_rail(to, p, right - 1, y - high, right + 2, y + high, base, by_day(grey(0.54f), day).x);
        for (int k = 0; k < WINDOWS[i].count; ++k, x += 14) {
            if (k) add_rail(to, p, x - 8, y - high, x - 6, y + high, base, by_day(grey(0.32f), day).x);
            Vert last[2];
            for (int row = 0; row <= ROWS; ++row) {
                float dy = high * (2 * (float)row / ROWS - 1);
                Vert now[2] = {drum_vert(p, x - WINDOW_WIDE, y, dy, base, by_day(grey(0.58f), day)),
                               drum_vert(p, x + WINDOW_WIDE, y, dy, base, by_day(grey(0.58f), day))};
                if (row) put_quad(to, last[0], last[1], now[1], now[0]);
                memcpy(last, now, sizeof last);
            }
            /* A drum turns while the one to its right goes from 9 to 0. */
            int one = 1;
            for (int n = WINDOWS[i].first - k; n > 0; --n) one *= 10;
            float whole = floorf(value / (float)one), rest = value - whole * (float)one;
            float turn = fmaxf(0, rest - (float)(one - 1));
            for (int n = 0; n < 2; ++n)
                if (n == 0 || turn > 0)
                    add_digit(to, p, x, y, base, (int)fmodf(whole + (float)n, 10),
                              ((float)n - turn) * NEXT_DIGIT, c->needle_colour);
        }
    }
}

/* ---- Lamps, buttons and labels --------------------------------------------- */

/* As the digits. */
static const signed char LETTERS[][36] = {
#define END 99, 99
#define UP 98, 98
    ['A' - 'A'] = {-4,6, -4,-2, -2,-6, 2,-6, 4,-2, 4,6, UP, -4,1, 4,1, END},
    ['B' - 'A'] = {-4,0, 3,0, 4,2, 4,4, 3,6, -4,6, -4,-6, 3,-6, 4,-4, 4,-2, 3,0, END},
    ['C' - 'A'] = {4,-4, 3,-6, -3,-6, -4,-4, -4,4, -3,6, 3,6, 4,4, END},
    ['D' - 'A'] = {-4,-6, 2,-6, 4,-4, 4,4, 2,6, -4,6, -4,-6, END},
    ['E' - 'A'] = {4,-6, -4,-6, -4,6, 4,6, UP, -4,0, 2,0, END},
    ['F' - 'A'] = {4,-6, -4,-6, -4,6, UP, -4,0, 2,0, END},
    ['G' - 'A'] = {4,-4, 3,-6, -3,-6, -4,-4, -4,4, -3,6, 3,6, 4,4, 4,1, 1,1, END},
    ['H' - 'A'] = {-4,-6, -4,6, UP, 4,-6, 4,6, UP, -4,0, 4,0, END},
    ['I' - 'A'] = {0,-6, 0,6, UP, -2,-6, 2,-6, UP, -2,6, 2,6, END},
    ['K' - 'A'] = {-4,-6, -4,6, UP, 4,-6, -4,1, UP, -1,-1, 4,6, END},
    ['L' - 'A'] = {-4,-6, -4,6, 4,6, END},
    ['M' - 'A'] = {-4,6, -4,-6, 0,0, 4,-6, 4,6, END},
    ['N' - 'A'] = {-4,6, -4,-6, 4,6, 4,-6, END},
    ['O' - 'A'] = {-3,-6, 3,-6, 4,-4, 4,4, 3,6, -3,6, -4,4, -4,-4, -3,-6, END},
    ['P' - 'A'] = {-4,6, -4,-6, 3,-6, 4,-4, 4,-1, 3,1, -4,1, END},
    ['R' - 'A'] = {-4,6, -4,-6, 3,-6, 4,-4, 4,-2, 3,0, -4,0, UP, 0,0, 4,6, END},
    ['S' - 'A'] = {4,-4, 3,-6, -3,-6, -4,-4, -4,-2, -3,0, 3,0, 4,2, 4,4, 3,6, -3,6, -4,4, END},
    ['T' - 'A'] = {-4,-6, 4,-6, UP, 0,-6, 0,6, END},
    ['U' - 'A'] = {-4,-6, -4,4, -3,6, 3,6, 4,4, 4,-6, END},
    ['V' - 'A'] = {-4,-6, 0,6, 4,-6, END},
    ['W' - 'A'] = {-4,-6, -2,6, 0,-1, 2,6, 4,-6, END},
    ['Y' - 'A'] = {-4,-6, 0,0, 4,-6, UP, 0,0, 0,6, END},
    ['J' - 'A'] = {4,-6, 4,4, 3,6, -3,6, -4,4, END},
    ['Q' - 'A'] = {-3,-6, 3,-6, 4,-4, 4,4, 3,6, -3,6, -4,4, -4,-4, -3,-6, UP, 1,2, 5,7, END},
    ['X' - 'A'] = {-4,-6, 4,6, UP, 4,-6, -4,6, END}, ['Z' - 'A'] = {-4,-6, 4,-6, -4,6, 4,6, END},
#undef END
#undef UP
};
static const signed char SMALL[][28] = {
#define END 99, 99
#define UP 98, 98
    ['a' - 'a'] = {-3,-2, 2,-2, 3,-1, 3,6, -2,6, -3,5, -3,3, -2,2, 3,2, END},
    ['b' - 'a'] = {-3,-6, -3,6, 2,6, 3,5, 3,-1, 2,-2, -3,-2, END},
    ['c' - 'a'] = {3,-2, -2,-2, -3,-1, -3,5, -2,6, 3,6, END},
    ['d' - 'a'] = {3,-6, 3,6, -2,6, -3,5, -3,-1, -2,-2, 3,-2, END},
    ['e' - 'a'] = {-3,2, 3,2, 3,-1, 2,-2, -2,-2, -3,-1, -3,5, -2,6, 3,6, END},
    ['f' - 'a'] = {3,-6, 1,-6, 0,-5, 0,6, UP, -2,-2, 2,-2, END},
    ['g' - 'a'] = {3,5, -2,5, -3,4, -3,-1, -2,-2, 3,-2, 3,8, 2,9, -3,9, END},
    ['h' - 'a'] = {-3,-6, -3,6, UP, -3,-2, 2,-2, 3,-1, 3,6, END},
    ['i' - 'a'] = {0,-2, 0,6, UP, 0,-5, 0,-4, END},
    ['j' - 'a'] = {1,-2, 1,8, 0,9, -2,9, UP, 1,-5, 1,-4, END},
    ['k' - 'a'] = {-3,-6, -3,6, UP, 2,-2, -3,2, UP, -1,1, 3,6, END},
    ['l' - 'a'] = {0,-6, 0,5, 1,6, 2,6, END},
    ['m' - 'a'] = {-4,6, -4,-2, 3,-2, 4,-1, 4,6, UP, 0,-2, 0,6, END},
    ['n' - 'a'] = {-3,6, -3,-2, 2,-2, 3,-1, 3,6, END},
    ['o' - 'a'] = {-2,-2, 2,-2, 3,-1, 3,5, 2,6, -2,6, -3,5, -3,-1, -2,-2, END},
    ['p' - 'a'] = {-3,9, -3,-2, 2,-2, 3,-1, 3,4, 2,5, -3,5, END},
    ['q' - 'a'] = {3,9, 3,-2, -2,-2, -3,-1, -3,4, -2,5, 3,5, END},
    ['r' - 'a'] = {-2,6, -2,-2, UP, -2,0, 0,-2, 3,-2, END},
    ['s' - 'a'] = {3,-2, -2,-2, -3,-1, -3,1, -2,2, 2,2, 3,3, 3,5, 2,6, -3,6, END},
    ['t' - 'a'] = {0,-5, 0,5, 1,6, 3,6, UP, -2,-2, 3,-2, END},
    ['u' - 'a'] = {-3,-2, -3,5, -2,6, 3,6, UP, 3,-2, 3,6, END},
    ['v' - 'a'] = {-3,-2, 0,6, 3,-2, END}, ['w' - 'a'] = {-4,-2, -2,6, 0,0, 2,6, 4,-2, END},
    ['x' - 'a'] = {-3,-2, 3,6, UP, 3,-2, -3,6, END},
    ['y' - 'a'] = {-3,-2, -3,4, -2,5, 3,5, UP, 3,-2, 3,8, 2,9, -3,9, END},
    ['z' - 'a'] = {-3,-2, 3,-2, -3,6, 3,6, END},
#undef END
#undef UP
};

static const signed char BRACKETS[2][12] = {{2,-7, 0,-4, -1,0, 0,4, 2,7, 99,99}, {-2,-7, 0,-4, 1,0, 0,4, -2,7, 99,99}};

const signed char *cockpit_glyph(char c)
{
    static const signed char DOT[] = {0,6, 99,99},
        MINUS[] = {-2,0, 2,0, 99,99}, SLASH[] = {-3,6, 3,-6, 99,99},
        DEGREE[] = {-1,-6, 1,-6, 2,-5, 2,-4, 1,-3, -1,-3, -2,-4, -2,-5, -1,-6, 99,99},
        PERCENT[] = {-5,-6, -3,-6, -2,-4, -2,-2, -3,0, -5,0, -6,-2, -6,-4, -5,-6, 98,98, 4,-6, -4,6, 98,98,
                     3,0, 5,0, 6,2, 6,4, 5,6, 3,6, 2,4, 2,2, 3,0, 99,99};
    if (c >= '0' && c <= '9') return DIGITS[c - '0'];
    if (c >= 'A' && c <= 'Z') return LETTERS[c - 'A'];
    if (c >= 'a' && c <= 'z') return SMALL[c - 'a'];
    switch (c) {
    case '(': return BRACKETS[0];
    case ')': return BRACKETS[1];
    case '.': return DOT;
    case '-': return MINUS;
    case '/': return SLASH;
    case '*': return DEGREE;
    case '%': return PERCENT;
    }
    return NULL;
}

/* The game's list. */
static const char *const LABELS[] = {
    "", "LAS", "EO", "IR", "HELL", "HVR", "M84L", "M83L", "M82L", "Mk84", "Mk83", "Mk82", "M82H", "AIM9L",
    "HARM", "DUR", "ECM", "FUEL", "ROCK",
};

enum { GREEN, RED, BLUE };
/* Off and on, and the text in each. */
static const Vec3 LENS[3][2] = {{{0.098f, 0.165f, 0.098f}, {0.098f, 1, 0.098f}},
                                {{0.231f, 0.098f, 0.098f}, {1, 0.098f, 0.098f}},
                                {{0.192f, 0.192f, 0.192f}, {0.176f, 0.529f, 1}}};
static const Vec3 WRITING[3][2] = {{{0.32f, 0.32f, 0.32f}, {0.05f, 0.05f, 0.05f}},
                                   {{0.36f, 0.32f, 0.32f}, {1, 1, 1}},
                                   {{0.36f, 0.36f, 0.36f}, {0.05f, 0.05f, 0.05f}}};

/* Lamps in the order of vr_protocol.h up to the buttons: middle and half of the
 * size with the frame, the frame and its brightness, one or two lines. */
static const struct { float x, y, w, h, frame, level; int colour; const char *text[2]; float wide, high; } PANES[] = {
    {373.3f, 463, 38.5f, 15.5f, 4, 0.30f, GREEN, {"GUN", "READY"}, 7.6f, 8},
    {457.3f, 463, 38.5f, 15.5f, 4, 0.30f, GREEN, {"STEERING", "ENGAGED"}, 7.4f, 8},
    {713.3f, 463.3f, 38, 15.5f, 4, 0.30f, RED, {"CAUTION", NULL}, 9.4f, 13},
    {797, 463.3f, 38, 15.5f, 4, 0.30f, RED, {"STALL", NULL}, 11, 13},
    {261, 490.5f, 13, 15, 3, 0.30f, RED, {"R", NULL}, 12, 14},
    {97.5f, 582.5f, 18.5f, 0, 3, 0.60f, RED, {"MALF", NULL}, 6.8f, 10},
    {960.3f, 541, 39, 16.5f, 4.5f, 0.80f, GREEN, {"AUTOPILOT", NULL}, 7.1f, 10},
    {1044.3f, 541, 38.5f, 16.5f, 4.5f, 0.80f, GREEN, {"SAS", NULL}, 9.4f, 12},
    {960.3f, 584.5f, 39, 16.5f, 4.5f, 0.80f, GREEN, {"ECM", NULL}, 9.4f, 12},
    {1044.3f, 584.5f, 38.5f, 16.5f, 4.5f, 0.80f, GREEN, {"BRAKE", NULL}, 9, 12},
};
/* The middle of the first of five buttons, the next ones are STEP to the right. */
static const struct { float x, y, step; int first, colour; const char *text[5]; } BUTTONS[] = {
    {510, 529, 41, LAMP_RWR, RED, {"PWR", "TEST", "HOFF", "PRI", "GND"}},
    {551 - 41, 582.5f, 41, LAMP_MFD, RED, {"PWR", "TEST", "DMG", "TV", "BRF"}},
    {47, 667, 46, LAMP_HUD, GREEN, {"TAPE", "TACN", "BARO", "LADR", "NITE"}},
};
/* The first pane of a station, and the middle of its label. */
static const float STATIONS[VR_STATIONS][4] = {
    {22, 1036, 49.5f, 1006}, {78, 1036, 104.5f, 1006}, {134, 1036, 159.5f, 1006}, {190, 1036, 213.5f, 1006},
    {157, 933, 184.5f, 903}, {214, 933, 240.5f, 903}, {271, 933, 294.5f, 903},
    {246, 1036, 268.5f, 1006}, {302, 1036, 322.5f, 1006}, {358, 1036, 376.5f, 1006}, {414, 1036, 431.5f, 1006},
};

/* What is lit shines as bright at night. */
static Vec3 lens(int colour, bool lit, float day)
{
    return lit ? LENS[colour][1] : by_day(LENS[colour][0], day);
}

static Rect around(float x, float y, float w, float h)
{
    return (Rect){x - w, y - h, x + w, y + h};
}

static Rect grown(Rect r, float by)
{
    return (Rect){r.x0 - by, r.y0 - by, r.x1 + by, r.y1 + by};
}

static Vert plain(const Panel *p, float x, float y, float height, Vec3 colour, float level)
{
    Vert v = art_vert(p, x, y, height, 1);
    v.u = -2;
    v.colour = plus(vec(0, 0, 0), colour, level);
    return v;
}

/* Four sides from one rectangle to another, with light from above. */
static void add_slopes(Verts *to, const Panel *p, Rect in, float high, Rect out, float low, Vec3 colour)
{
    static const float raised[4] = {1.25f, 0.72f, 0.55f, 1.02f}, sunk[4] = {0.50f, 0.95f, 1.15f, 0.68f},
                       level[4] = {1, 1, 1, 1};
    const float *light = high > low ? raised : high < low ? sunk : level;
    const float a[4][2] = {{in.x0, in.y0}, {in.x1, in.y0}, {in.x1, in.y1}, {in.x0, in.y1}};
    const float b[4][2] = {{out.x0, out.y0}, {out.x1, out.y0}, {out.x1, out.y1}, {out.x0, out.y1}};
    for (int i = 0; i < 4; ++i) {
        int k = (i + 1) % 4;
        put_quad(to, plain(p, a[i][0], a[i][1], high, colour, light[i]), plain(p, a[k][0], a[k][1], high, colour, light[i]),
                 plain(p, b[k][0], b[k][1], low, colour, light[i]), plain(p, b[i][0], b[i][1], low, colour, light[i]));
    }
}

/* EDGE: how bright it is there. */
static void add_tile(Verts *to, const Panel *p, Rect r, float height, Vec3 colour, float edge)
{
    const float at[4][2] = {{r.x0, r.y0}, {r.x1, r.y0}, {r.x1, r.y1}, {r.x0, r.y1}};
    Vert middle = plain(p, (r.x0 + r.x1) / 2, (r.y0 + r.y1) / 2, height, colour, 1);
    for (int i = 0; i < 4; ++i) {
        int k = (i + 1) % 4;
        put(to, middle);
        put(to, plain(p, at[i][0], at[i][1], height, colour, edge));
        put(to, plain(p, at[k][0], at[k][1], height, colour, edge));
    }
}

/* Around X and Y, turned to the right. WIDE is from one letter to the next, HALF
 * that of a stroke. */
static void add_turned_text(Verts *to, const Panel *p, const char *text, float x, float y, float turn, float wide,
                            float high, float half, float height, Vec3 colour)
{
    const float sx = wide * 0.72f / 8, sy = high / 12, c = cosf(turn), s = sinf(turn);
    float along = -wide * ((float)strlen(text) - 1) / 2;
    for (; *text; ++text, along += wide) {
        const signed char *at = cockpit_glyph(*text);
        for (; at && at[0] != 99 && at[2] != 99; at += 2) {
            if (at[0] == 98 || at[2] == 98) continue;
            const float ax = along + sx * at[0], ay = sy * at[1], bx = along + sx * at[2], by = sy * at[3];
            float x0 = x + ax * c - ay * s, y0 = y + ax * s + ay * c, x1 = x + bx * c - by * s, y1 = y + bx * s + by * c;
            float far = fmaxf(hypotf(x1 - x0, y1 - y0), 1e-3f);
            float ex = (x1 - x0) / far * half, ey = (y1 - y0) / far * half;
            x0 -= ex * 0.6f, y0 -= ey * 0.6f, x1 += ex * 0.6f, y1 += ey * 0.6f;
            put_quad(to, plain(p, x0 - ey, y0 + ex, height, colour, 1), plain(p, x1 - ey, y1 + ex, height, colour, 1),
                     plain(p, x1 + ey, y1 - ex, height, colour, 1), plain(p, x0 + ey, y0 - ex, height, colour, 1));
        }
    }
}

static void add_heavy_text(Verts *to, const Panel *p, const char *text, float x, float y, float wide, float high,
                           float half, float height, Vec3 colour)
{
    add_turned_text(to, p, text, x, y, 0, wide, high, half, height, colour);
}

static void add_text(Verts *to, const Panel *p, const char *text, float x, float y, float wide, float high,
                     float height, Vec3 colour)
{
    add_heavy_text(to, p, text, x, y, wide, high, 0.42f + 0.018f * high, height, colour);
}

/* A line of glass that shines, HALF of its width to each side. */
static void add_line(Verts *to, const Panel *p, float x0, float y0, float x1, float y1, float half, float height,
                     Vec3 colour)
{
    float far = fmaxf(hypotf(x1 - x0, y1 - y0), 1e-3f), ex = (x1 - x0) / far * half, ey = (y1 - y0) / far * half;
    put_quad(to, plain(p, x0 - ey, y0 + ex, height, colour, 1), plain(p, x1 - ey, y1 + ex, height, colour, 1),
             plain(p, x1 + ey, y1 - ex, height, colour, 1), plain(p, x0 + ey, y0 - ex, height, colour, 1));
}

/* The radar screen: a line from the middle to each, and a box around one that
 * is locked on. */
static void add_contacts(Verts *to, const Panel *p, const struct CockpitGl *c, float part)
{
    const float x = 377.5f, y = 587.5f, r = 86, low = dial_height(x, y) + 0.0004f, BOX = 5;
    for (int i = 0; i < VR_CONTACTS; ++i) {
        if (!c->contacts[i].far) continue;
        const Vec3 colour = c->contact_colour[c->contacts[i].kind & CONTACT_FIRED ? 1 : 0];
        float a = c->contact_from[i][0] + part * c->contact_by[i][0];
        float far = r * (c->contact_from[i][1] + part * c->contact_by[i][1]);
        /* Later ones are above those before. */
        const float height = low + 0.00005f * (float)i;
        add_line(to, p, x, y, x + far * sinf(a), y - far * cosf(a), 0.8f, height, colour);
        if (!(c->contacts[i].kind & CONTACT_LOCKED)) continue;
        far = fminf(far, r - BOX);
        const float bx = x + far * sinf(a), by = y - far * cosf(a);
        static const float turns[5][2] = {{0, -1}, {1, 0}, {0, 1}, {-1, 0}, {0, -1}};
        for (int k = 0; k < 4; ++k)
            add_line(to, p, bx + BOX * turns[k][0], by + BOX * turns[k][1], bx + BOX * turns[k + 1][0],
                     by + BOX * turns[k + 1][1], 0.8f, height, c->contact_colour[1]);
    }
}

/* The compass right of the HUD: a drum with a scale, seen from outside, so that
 * its numbers go down to the right. */
static void add_compass(Verts *to, const Panel *p, float heading, float day)
{
    enum { STRIPS = 12 };
#define DAY(COLOUR) by_day((COLOUR), day)
    const float x = 835.5f, y = 85.5f, r = 51.6f, half = 35.5f, high = 14.5f;
    const float low = dial_height(x, y) + 0.0006f, front = low + 0.0016f, ink = low + 0.0002f;
    const Vec3 paper = DAY(grey(0.96f)), black = DAY(grey(0.10f)), metal = DAY(grey(0.17f)), yellow = DAY(vec(0.75f, 0.62f, 0.12f));
    /* The face, as the game's has a tape painted on it. */
    for (int i = 0; i < 40; ++i) {
        const float a = SDL_PI_F * (float)i / 20, b = a + SDL_PI_F / 20, fx = 833.5f, fy = 84.5f, all = 47.8f, back = low - 0.0004f;
        put(to, plain(p, fx, fy, back, metal, 0.62f));
        put(to, plain(p, fx + all * cosf(a), fy + all * sinf(a), back, metal, 0.50f + 0.10f * sinf(a)));
        put(to, plain(p, fx + all * cosf(b), fy + all * sinf(b), back, metal, 0.50f + 0.10f * sinf(b)));
    }
    for (int i = 0; i < STRIPS; ++i) {
        const float a = half * (2 * (float)i / STRIPS - 1), b = a + 2 * half / STRIPS;
        const float la = sqrtf(1 - a * a / (r * r)) * 1.25f - 0.25f, lb = sqrtf(1 - b * b / (r * r)) * 1.25f - 0.25f;
        put_quad(to, plain(p, x + a, y - high, low, paper, la), plain(p, x + b, y - high, low, paper, lb),
                 plain(p, x + b, y + high, low, paper, lb), plain(p, x + a, y + high, low, paper, la));
    }
    for (int i = 0; i < 36; ++i) {
        const float a = remainderf(heading - (float)i * SDL_PI_F / 18, 2 * SDL_PI_F), at = r * sinf(a), near = cosf(a);
        if (near < 0.5f || fabsf(at) > half + 4) continue;
        const bool number = i % 3 == 0;
        for (int s = -1; s <= 1 && fabsf(at) < half; s += 2)
            add_line(to, p, x + at, y + (float)s * high, x + at, y + (float)s * (high - (number ? 6 : 4)),
                     (number ? 0.7f : 0.5f) * near, ink, black);
        if (!number) continue;
        char text[3] = {(char)('0' + (i >= 10 ? i / 10 : i)), (char)(i >= 10 ? '0' + i % 10 : 0), 0};
        add_heavy_text(to, p, text, x + at, y, 8.2f * near, 10.5f, 0.6f, ink, black);
    }
    /* Its frame, and what points to the heading. */
    const Rect in = {x - half, y - high, x + half, y + high}, top = {in.x0 - 1.5f, in.y0 - 1, in.x1 + 1.5f, in.y1 + 1},
               wide = {in.x0 - 8, in.y0 - 3, in.x1 + 8, in.y1 + 3}, out = {wide.x0 - 1.5f, wide.y0 - 1.5f, wide.x1 + 1.5f, wide.y1 + 1.5f};
    add_slopes(to, p, in, low, top, front, metal);
    add_slopes(to, p, top, front, wide, front, metal);
    add_slopes(to, p, wide, front, out, low - 0.0003f, metal);
    for (int s = -1; s <= 1; s += 2) for (int k = -1; k <= 1; k += 2)
        add_line(to, p, x, y + (float)s * (high + 5.5f), x + (float)k * 6, y + (float)s * (high + 15), 0.75f, low, yellow);
#undef DAY
}

/* A handle to pull, with stripes and a white band around X and Y. */
static void add_fire_handle(Verts *to, const Panel *p, float x, float y, const char *top, const char *low,
                            bool fire, float day)
{
    enum { RINGS = 5 };
    /* A foot, the side, a round edge. */
    static const float less[RINGS] = {3, 3, 0, 0.8f, 3}, high[RINGS] = {0, 0.004f, 0.006f, 0.0118f, 0.0130f};
    const float wide = 65.5f, tall = 26, ink = 0.0002f, up = high[RINGS - 1];
    const Vec3 yellow = by_day(vec(1, 1, 0.1f), day), black = by_day(grey(0.08f), day);
    Vert rings[RINGS][AROUND];
    for (int k = 0; k < RINGS; ++k) for (int j = 0; j < AROUND; ++j) {
        float at[2], n[2];
        corner(j, wide - less[k], tall - less[k], 8 - less[k] / 2, at, n);
        rings[k][j] = plain(p, x + at[0], y + at[1], high[k], yellow,
                            k == RINGS - 1 ? 1 : k < 2 ? 0.25f : 0.80f - 0.22f * n[1] - 0.08f * n[0]);
    }
    for (int j = 0; j < AROUND; ++j) {
        int next = (j + 1) % AROUND;
        for (int k = 0; k < RINGS - 1; ++k)
            put_quad(to, rings[k][j], rings[k][next], rings[k + 1][next], rings[k + 1][j]);
        put(to, plain(p, x, y, up, yellow, 1)), put(to, rings[RINGS - 1][j]), put(to, rings[RINGS - 1][next]);
    }
    const Vec3 stripe = fire ? LENS[RED][1] : black;
    for (int k = 0; k < 2; ++k) for (int i = 0; i < 3; ++i) {
        float left = x - 54.5f + 37.5f * (float)i, high_y = y + (k ? 12.5f : -23), low_y = high_y + 10.5f;
        put_quad(to, plain(p, left, low_y, up + ink, stripe, 1), plain(p, left + 14, low_y, up + ink, stripe, 1),
                 plain(p, left + 25, high_y, up + ink, stripe, 1), plain(p, left + 11, high_y, up + ink, stripe, 1));
    }
    add_tile(to, p, (Rect){x - wide + 3, y - 12.5f, x + wide - 3, y + 12.5f}, up + ink, grey(day), 0.94f);
    const float text = up + 2 * ink;
    add_heavy_text(to, p, "FIRE", x - 43, y, 8.6f, 10, 1.15f, text, black);
    add_heavy_text(to, p, "(", x - 21.5f, y, 9, 11, 0.85f, text, black);
    add_heavy_text(to, p, ")", x + 16.5f, y, 9, 11, 0.85f, text, black);
    add_heavy_text(to, p, "PULL", x + 40.5f, y, 8.8f, 10, 1.15f, text, black);
    if (low) {
        add_heavy_text(to, p, top, x - 2.5f, y - 5.6f, 8.4f, 7.6f, 0.75f, text, black);
        add_heavy_text(to, p, low, x - 2.5f, y + 5.6f, 8.4f, 7.6f, 0.75f, text, black);
    } else {
        add_heavy_text(to, p, top, x - 2.5f, y, 8.4f, 8, 0.75f, text, black);
    }
}

static void add_round_lamp(Verts *to, const Panel *p, float x, float y, float r, float frame, Vec3 metal, Vec3 colour)
{
    enum { SIDES = 40 };
    const float far[4] = {r, r - 1, r - frame + 0.8f, r - frame}, high[4] = {0, 0.0035f, 0.0035f, 0.0020f};
    Vert last[4], middle = plain(p, x, y, 0.0026f, colour, 1);
    for (int i = 0; i <= SIDES; ++i) {
        float t = 2 * SDL_PI_F * (float)i / SIDES, cx = cosf(t), cy = sinf(t);
        Vert now[4];
        for (int k = 0; k < 4; ++k)
            now[k] = plain(p, x + cx * far[k], y + cy * far[k], high[k], metal, k == 3 ? 1 + 0.4f * cy : 1 - 0.4f * cy);
        for (int k = 0; i && k < 3; ++k) put_quad(to, last[k], now[k], now[k + 1], last[k + 1]);
        if (i) {
            Vert a = last[3], b = now[3];
            a.colour = b.colour = plus(vec(0, 0, 0), colour, 0.8f);
            put(to, middle), put(to, a), put(to, b);
        }
        memcpy(last, now, sizeof last);
    }
}

static void add_lamps(Verts *to, const Panel *p, const struct CockpitGl *c)
{
    const float TOP = 0.0035f, GLASS = 0.0021f, INK = 0.0002f, day = c->needle_colour.x;
#define DAY(COLOUR) by_day((COLOUR), day)
#define LIT(I) (c->lamps.lit[(I) / 32] >> (I) % 32 & 1)
    for (int i = 0; i < (int)SDL_arraysize(PANES); ++i) {
        float x = PANES[i].x, y = PANES[i].y, frame = PANES[i].frame;
        Vec3 metal = DAY(grey(PANES[i].level)), glass = lens(PANES[i].colour, LIT(i), day);
        if (PANES[i].h > 0) {
            Rect all = around(x, y, PANES[i].w, PANES[i].h);
            add_slopes(to, p, grown(all, -1), TOP, all, 0, metal);
            add_slopes(to, p, grown(all, 0.8f - frame), TOP, grown(all, -1), TOP, metal);
            add_slopes(to, p, grown(all, -frame), GLASS, grown(all, 0.8f - frame), TOP, metal);
            add_tile(to, p, grown(all, -frame), GLASS, glass, 0.82f);
        } else {
            add_round_lamp(to, p, x, y, PANES[i].w, frame, metal, glass);
        }
        const char *const *text = PANES[i].text;
        for (int k = 0; k < 2 && text[k]; ++k)
            add_text(to, p, text[k], x, y + (text[1] ? (float)(2 * k - 1) * 5.4f : 0), PANES[i].wide, PANES[i].high,
                     (PANES[i].h > 0 ? GLASS : 0.0026f) + INK, DAY(WRITING[PANES[i].colour][LIT(i)]));
    }
    for (int i = 0; i < (int)SDL_arraysize(BUTTONS); ++i) for (int k = 0; k < 5; ++k) {
        float x = BUTTONS[i].x + BUTTONS[i].step * (float)k, y = BUTTONS[i].y;
        const float edge = 0.0036f, high = 0.0046f;
        Vec3 cap = DAY(grey(0.47f)), glass = lens(BUTTONS[i].colour, LIT(BUTTONS[i].first + k), day);
        Rect all = around(x, y, 19.5f, 19.5f);
        add_slopes(to, p, grown(all, -1.2f), edge, all, 0, cap);
        add_slopes(to, p, grown(all, -3.5f), high, grown(all, -1.2f), edge, cap);
        add_tile(to, p, grown(all, -3.5f), high, cap, 0.93f);
        add_text(to, p, BUTTONS[i].text[k], x, y - (BUTTONS[i].first == LAMP_HUD ? 5 : 7), 7.2f, 9.5f, high + INK,
                 DAY(grey(0.96f)));
        if (BUTTONS[i].first == LAMP_HUD) {
            for (int n = 0; n < 2; ++n) {
                float r = n ? 0 : 1.2f, at = high + INK * (float)(n + 1);
                Vec3 colour = n ? glass : DAY(grey(0.2f));
                put(to, plain(p, x, y + 4.5f - 1.4f * r, at, colour, 1));
                put(to, plain(p, x - 8 - 1.8f * r, y + 13 + r, at, colour, 0.85f));
                put(to, plain(p, x + 8 + 1.8f * r, y + 13 + r, at, colour, 0.85f));
            }
        } else {
            Rect line = around(x, y + 5.5f, 12.5f, 2.3f);
            add_slopes(to, p, line, high + 0.0001f, grown(line, 1.4f), high + 0.0006f, cap);
            add_slopes(to, p, grown(line, 1.4f), high + 0.0006f, grown(line, 2.4f), high, cap);
            add_tile(to, p, line, high + 0.0002f, glass, 0.85f);
        }
    }
    add_fire_handle(to, p, 401.3f, 419, "L", "ENG", LIT(LAMP_FIRE), day);
    add_fire_handle(to, p, 581.5f, 419, "APU", NULL, LIT(LAMP_FIRE + 1), day);
    add_fire_handle(to, p, 764, 416.5f, "R", "ENG", LIT(LAMP_FIRE + 2), day);
    /* Coloured parts of the scales of the engines: dial, from and till. */
    for (int i = 0; i < 13; ++i) {
        enum { GOOD, BAD, CARE };
        static const Vec3 colours[] = {{0.09f, 0.50f, 0.09f}, {0.66f, 0.09f, 0.09f}, {0.85f, 0.80f, 0.10f}};
        static const struct { float x, y, from, till; int colour; } arcs[13] = {
            {778, 932, 171, 318, GOOD}, {778, 932, 318, 350, BAD}, {883, 932, 171, 318, GOOD}, {883, 932, 318, 350, BAD},
            {991.5f, 932, 156, 391, GOOD}, {991.5f, 932, 134, 156, BAD},
            {1096.5f, 932, 156, 391, GOOD}, {1096.5f, 932, 134, 156, BAD},
            {778, 1037, 174, 306, GOOD}, {778, 1037, 306, 328, BAD}, {883, 1037, 174, 306, GOOD}, {883, 1037, 306, 328, BAD},
            {883, 1141.5f, 177, 326, GOOD},
        };
        const float r0 = 47.6f, r1 = 50.6f, at = dial_height(arcs[i].x, arcs[i].y) + INK;
        for (int part = 0; part < (i == 12 ? 2 : 1); ++part) {
            float from = part ? 326 : arcs[i].from, till = part ? 350 : arcs[i].till;
            int steps = (int)((till - from) / 5) + 1;
            Vec3 colour = DAY(colours[part ? CARE : arcs[i].colour]);
            for (int k = 0; k < steps; ++k) {
                float a = (from + (till - from) * (float)k / (float)steps) * SDL_PI_F / 180;
                float b = (from + (till - from) * (float)(k + 1) / (float)steps) * SDL_PI_F / 180;
#define ON(R, A) plain(p, arcs[i].x + (R) * sinf(A), arcs[i].y - (R) * cosf(A), at, colour, 1)
                put_quad(to, ON(r0, a), ON(r0, b), ON(r1, b), ON(r1, a));
#undef ON
            }
        }
    }
    /* The striped mark on the dial for the speed, which never moves. */
    for (int k = 0; k < 12; ++k) {
        const float x = 346.5f + 4 * (float)k, y = 772, high = dial_height(x, y) + INK;
        for (int dark = 0; dark < 2; ++dark) {
            Vec3 colour = DAY(dark ? vec(0.1f, 0.1f, 0.1f) : vec(1, 0.95f, 0.1f));
            float a = x + 2.4f * (float)dark, b = a + (dark ? 1.6f : 2.4f);
            put_quad(to, plain(p, a + 1.2f, y - 1.6f, high, colour, 1), plain(p, b + 1.2f, y - 1.6f, high, colour, 1),
                     plain(p, b - 1.2f, y + 1.6f, high, colour, 1), plain(p, a - 1.2f, y + 1.6f, high, colour, 1));
        }
    }
    /* Beside the HUD: the signs for the angle of attack, and three lamps that
     * the game never changes. */
    for (int i = 0; i < 3; ++i) {
        const Vec3 metal = DAY(grey(0.20f)), sign = lens(i == 1 ? GREEN : RED, LIT(LAMP_ATTACK + i), day);
        const float y = 172 + 30.5f * (float)i, ink = GLASS + INK;
        Rect pane = around(325, y, 21, 14);
        add_slopes(to, p, grown(pane, 2.5f), TOP, grown(pane, 3.5f), 0, metal);
        add_slopes(to, p, pane, GLASS, grown(pane, 2.5f), TOP, metal);
        add_tile(to, p, pane, GLASS, DAY(grey(0.085f)), 1);
        if (i == 1) {
            for (int k = 0; k < 24; ++k) {
                /* Open at both sides. */
                float a = (28 + 124 * (float)(k % 12) / 12 + (k < 12 ? 0 : 180)) * SDL_PI_F / 180, b = a + 124 * SDL_PI_F / 180 / 12;
                add_line(to, p, 325 + 10.8f * cosf(a), y + 10.8f * sinf(a), 325 + 10.8f * cosf(b), y + 10.8f * sinf(b),
                         1.3f, ink, sign);
            }
        } else {
            float way = i ? -1 : 1;
            for (int s = -1; s <= 1; s += 2)
                add_line(to, p, 325 + (float)s * 10, y - way * 11.5f, 325 + (float)s * 2.8f, y + way * 11.5f, 1.2f, ink, sign);
        }
        static const char *const names[3] = {"READY", "LATCH", "DISCON"};
        pane = around(831.5f, 162.5f + 28 * (float)i, 25, 11.5f);
        add_slopes(to, p, grown(pane, 1.6f), TOP, grown(pane, 2.6f), 0, metal);
        add_slopes(to, p, pane, GLASS, grown(pane, 1.6f), TOP, metal);
        add_tile(to, p, pane, GLASS, DAY(vec(0.627f, 0.098f, 0.098f)), 0.85f);
        add_text(to, p, names[i], 831.5f, 162.5f + 28 * (float)i, i == 2 ? 7.6f : 8.8f, 11.5f, ink, DAY(grey(0.30f)));
    }
    /* Lights of the gear on their dial: nose, left, right. */
    for (int i = 0; i < 3; ++i) {
        static const float places[3][2] = {{43, 758}, {26, 783}, {60, 783}};
        const float x = places[i][0], y = places[i][1], low = dial_height(x, y);
        bool down = LIT(LAMP_GEAR_DOWN + i), moves = LIT(LAMP_GEAR_MOVES + i);
        Vec3 glass = lens(down ? GREEN : RED, down || moves, day);
        const float shape[5][2] = {{0, -18}, {5.5f, -13}, {5.5f, 18}, {-5.5f, 18}, {-5.5f, -13}};
        static const float light[5] = {1.0f, 0.55f, 0.45f, 0.75f, 1.1f};
        for (int k = 0; k < 5; ++k) {
            const float *a = shape[k], *b = shape[(k + 1) % 5];
            const float in = 0.82f, high = low + 0.0018f;
            Vert top[2] = {plain(p, x + a[0] * in, y + a[1] * 0.93f, high, glass, 0.88f),
                           plain(p, x + b[0] * in, y + b[1] * 0.93f, high, glass, 0.88f)};
            put(to, plain(p, x, y, high, glass, 1)), put(to, top[0]), put(to, top[1]);
            put_quad(to, plain(p, x + a[0], y + a[1], low + 0.0002f, glass, light[k] * 0.8f),
                     plain(p, x + b[0], y + b[1], low + 0.0002f, glass, light[k] * 0.8f),
                     (Vert){top[1].at, top[1].normal, -2, 0, plus(vec(0, 0, 0), glass, light[k])},
                     (Vert){top[0].at, top[0].normal, -2, 0, plus(vec(0, 0, 0), glass, light[k])});
        }
    }
    for (int i = 0; i < VR_STATIONS; ++i) {
        const float *at = STATIONS[i];
        const Vec3 metal = DAY(grey(0.82f));
        Rect all = {at[0] - 1, at[1] - 1, at[0] + 47, at[1] + 47};
        add_slopes(to, p, grown(all, 2), TOP, grown(all, 3), 0, metal);
        add_slopes(to, p, all, TOP, grown(all, 2), TOP, metal);
        for (int k = 0; k < 4; ++k) {
            static const int colours[4] = {GREEN, GREEN, BLUE, RED};
            char number[3] = {(char)(i >= 9 ? '1' : '1' + i), (char)(i >= 9 ? '0' + i - 9 : 0), 0};
            const char *text = k < 2 ? "R" : k == 3 ? "E" : number;
            int on = LIT(LAMP_STATIONS + 4 * i + k), colour = colours[k];
            float x = at[0] + 11 + 24 * (float)(k % 2), y = at[1] + 11 + 24 * (float)(k / 2);
            Rect pane = around(x, y, 11, 11);
            add_slopes(to, p, pane, GLASS, grown(pane, 1), TOP, metal);
            add_tile(to, p, pane, GLASS, lens(colour, on, day), 0.85f);
            add_text(to, p, text, x, y, k == 2 && i >= 9 ? 9 : 11.5f, 13, GLASS + INK, DAY(WRITING[colour][on]));
        }
        Rect plate = around(at[2], at[3], 17.5f, 6.5f);
        add_slopes(to, p, grown(plate, 1.2f), 0.0014f, grown(plate, 2), 0, DAY(grey(0.40f)));
        add_slopes(to, p, plate, 0.0006f, grown(plate, 1.2f), 0.0014f, DAY(grey(0.40f)));
        add_tile(to, p, plate, 0.0006f, DAY(grey(0.56f)), 0.95f);
        int label = c->lamps.labels[i];
        if (label > 0 && label < (int)SDL_arraysize(LABELS))
            add_text(to, p, LABELS[label], at[2], at[3] - 0.5f, 6.5f, 9, 0.0006f + INK, DAY(grey(1)));
    }
#undef LIT
#undef DAY
}

/* AGAIN: the panel is another one. */
static void take_lamps(GlView *v, const GlPanel *panel, Vec3 colour_before, bool again)
{
    struct CockpitGl *c = v->cockpit;
    if (!panel->lamps) {
        c->with_lamps = false;
        c->lamp_verts = 0;
        return;
    }
    if (c->with_lamps && !again && memcmp(&c->lamps, panel->lamps, sizeof c->lamps) == 0 &&
        memcmp(&c->needle_colour, &colour_before, sizeof colour_before) == 0) return;
    Verts to = {0};
    float art = (float)c->width / ART_WIDTH;
    Panel p = {.c = c, .art = art, .size = DISTANCE / (float)c->focal * art, .shift = cockpit_art_shift(c->width)};
    c->lamps = *panel->lamps;
    c->with_lamps = true;
    add_lamps(&to, &p, c);
    c->lamp_verts = upload(v, c->lamp_vbo, &to);
}

/* ---- Drawing --------------------------------------------------------------- */

int cockpit_gl_open(GlView *v)
{
    struct CockpitGl *c = calloc(1, sizeof *c);
    if (!c) return -1;
    v->cockpit = c;
    if (gl_link(v, COCKPIT_VS, COCKPIT_FS, NULL, 0, &c->prog) != 0) return -1;
    v->gl.UseProgram(c->prog);
    v->gl.Uniform1i(gl_uniform(v, c->prog, "panel"), 0);
    v->gl.Uniform1i(gl_uniform(v, c->prog, "marks"), 1);
    c->u_ink = gl_uniform(v, c->prog, "ink");
    c->u_rows = gl_uniform(v, c->prog, "rows");
    c->u_lift = gl_uniform(v, c->prog, "lift");
    c->u_matrix = gl_uniform(v, c->prog, "matrix");
    c->u_part = gl_uniform(v, c->prog, "part");
    c->u_eye = gl_uniform(v, c->prog, "eye");
    c->u_sun = gl_uniform(v, c->prog, "sun");
    c->u_gain = gl_uniform(v, c->prog, "gain");
    c->u_shift = gl_uniform(v, c->prog, "shift");
    c->u_alpha = gl_uniform(v, c->prog, "alpha");
    v->gl.GenBuffers(1, &c->shape_vbo);
    v->gl.GenBuffers(1, &c->panel_vbo);
    v->gl.GenBuffers(1, &c->needle_vbo);
    v->gl.GenBuffers(1, &c->lamp_vbo);
    Verts shape = {0};
    add_canopy(&shape);
    add_consoles(&shape);
    add_stick_and_seat(&shape);
    int front = shape.count;
    add_seat_back(&shape);
    c->back_verts = shape.count - front;
    int shape_count = shape.count;
    add_held(&shape, c->part_verts);
    c->shape_verts = upload(v, c->shape_vbo, &shape) ? shape_count : 0;
    return gl_ok(v, "cockpit setup");
}

void cockpit_gl_close(GlView *v)
{
    struct CockpitGl *c = v->cockpit;
    if (!c) return;
    if (c->shape_vbo) v->gl.DeleteBuffers(1, &c->shape_vbo);
    if (c->panel_vbo) v->gl.DeleteBuffers(1, &c->panel_vbo);
    if (c->ink) v->gl.DeleteTextures(1, &c->ink);
    if (c->lamp_vbo) v->gl.DeleteBuffers(1, &c->lamp_vbo);
    if (c->needle_vbo) v->gl.DeleteBuffers(1, &c->needle_vbo);
    if (c->prog) v->gl.DeleteProgram(c->prog);
    free(c);
    v->cockpit = NULL;
}

static void make_ink(GlView *v)
{
    struct CockpitGl *c = v->cockpit;
    unsigned char *ink = cockpit_ink_draw();
    v->gl.GenTextures(1, &c->ink);
    v->gl.ActiveTexture(GL_TEXTURE0);
    v->gl.BindTexture(GL_TEXTURE_2D, c->ink);
    if (ink) v->gl.TexImage2D(GL_TEXTURE_2D, 0, GL_R8, COCKPIT_INK_WIDTH, COCKPIT_INK_HEIGHT, 0, GL_RED, GL_UNSIGNED_BYTE, ink);
    v->gl.GenerateMipmap(GL_TEXTURE_2D);
    v->gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    v->gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    v->gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    v->gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    free(ink);
}

void cockpit_gl_panel(GlView *v, const GlPanel *panel)
{
    struct CockpitGl *c = v->cockpit;
    if (!c->ink) make_ink(v);
    for (int i = 0; i < 2; ++i) v->cockpit_shake[i] = panel->window ? panel->shake[i] : 0;
    take_held(c, panel);
    take_drums(c, panel);
    take_horizon(c, panel);
    take_contacts(c, panel);
    const Vec3 colour_before = c->needle_colour;
    take_needles(c, panel);
    take_switches(c, panel);
    if (panel->glass == c->glass && panel->width == c->width && panel->height == c->height &&
        panel->top == c->top && panel->focal == c->focal && panel->window == c->window) {
        take_lamps(v, panel, colour_before, false);
        return;
    }
    c->window = panel->window;
    c->lean = panel->window ? 0 : LEAN;
    c->glass = panel->glass;
    c->width = panel->width;
    c->height = panel->height;
    c->top = panel->top;
    c->focal = panel->focal;
    build_panel(v);
    take_lamps(v, panel, colour_before, true);
}

float cockpit_gl_day(const GlView *v)
{
    return v->cockpit->needle_colour.x;
}

bool cockpit_gl_ready(const GlView *v, bool window)
{
    return v->cockpit->window == window && v->cockpit->panel_verts && v->cockpit->shape_verts;
}

static void draw(GlView *v, unsigned vbo, int first, int count)
{
    const int stride = (int)sizeof(Vert);
    if (!count) return;
    v->gl.BindBuffer(GL_ARRAY_BUFFER, vbo);
    v->gl.VertexAttribPointer(0, 3, GL_FLOAT, 0, stride, (const void *)offsetof(Vert, at));
    v->gl.VertexAttribPointer(1, 3, GL_FLOAT, 0, stride, (const void *)offsetof(Vert, normal));
    v->gl.VertexAttribPointer(2, 2, GL_FLOAT, 0, stride, (const void *)offsetof(Vert, u));
    v->gl.VertexAttribPointer(3, 3, GL_FLOAT, 0, stride, (const void *)offsetof(Vert, colour));
    v->gl.DrawArrays(GL_TRIANGLES, first, count);
}

/* Turned as by lean() around PIVOT, then moved forward. */
static void place_part(GlView *v, float side, float back, float forward)
{
    float m[16] = {0};
    const Vec3 axes[3] = {lean(vec(1, 0, 0), side, back), lean(vec(0, 1, 0), side, back),
                          lean(vec(0, 0, 1), side, back)};
    Vec3 at = plus(PIVOT, lean(PIVOT, side, back), -1);
    for (int i = 0; i < 3; ++i) m[4*i] = axes[i].x, m[4*i + 1] = axes[i].y, m[4*i + 2] = axes[i].z;
    m[12] = at.x, m[13] = at.y, m[14] = at.z + forward, m[15] = 1;
    v->gl.UniformMatrix4fv(v->cockpit->u_part, 1, 0, m);
}

/* Throttles, pedals and the stick. Each of HELD goes from -1 to 1. */
static void draw_held(GlView *v, const float held[VR_CONTROLS], float side, float back)
{
    const struct CockpitGl *c = v->cockpit;
    for (int i = 0; c->shape_verts && i < PARTS_HELD; ++i) {
        if (i == PART_STICK) place_part(v, side, back, 0);
        else if (i >= PART_PEDALS) place_part(v, 0, 0, held[CONTROL_RUDDER] * (i == PART_PEDALS ? 0.05f : -0.05f));
        else place_part(v, 0, 0, 0.082f * held[CONTROL_THROTTLE_LEFT + i - PART_THROTTLES]);
        draw(v, c->shape_vbo, c->part_verts[i], c->part_verts[i + 1] - c->part_verts[i]);
    }
    place_part(v, 0, 0, 0);
}

/* All that moves. */
static void draw_needles(GlView *v)
{
    struct CockpitGl *c = v->cockpit;
    Verts to = {0};
    float art = (float)c->width / ART_WIDTH, part = turned(c);
    Panel p = {.c = c, .art = art, .size = DISTANCE / (float)c->focal * art, .shift = cockpit_art_shift(c->width)};
    float held[VR_CONTROLS];
    for (int i = 0; i < VR_CONTROLS; ++i) held[i] = c->held[i] + part * c->held_by[i];
    const float side = 0.20f * held[CONTROL_ROLL], back = 0.17f * held[CONTROL_PITCH];
    draw_held(v, held, side, back);
    add_boot(&to, side, back);
    if (c->horizon) add_horizon(&to, &p, c);
    add_slip_ball(&to, &p, c->horizon ? SDL_clamp(c->slip + part * c->slip_by, -1.0f, 1.0f) : 0);
    if (c->horizon) add_compass(&to, &p, c->heading + part * c->heading_by, c->needle_colour.x);
    if (c->counted) add_counters(&to, &p, c);
    add_contacts(&to, &p, c, part);
    for (int i = 0; i < c->needle_count; ++i)
        if (c->needles[i].length)
            add_needle(&to, &p, &c->needles[i], c->from[i] + part * c->by[i], c->needle_colour);
    for (size_t i = 0; i < SDL_arraysize(CONTROLS); ++i) {
        const struct control *o = &CONTROLS[i];
        (o->lever ? add_lever : add_knob)(&to, &p, o, o->which < 0 ? 0 : position(c, o->which));
    }
    if (to.count) draw(v, c->needle_vbo, 0, upload(v, c->needle_vbo, &to));
    else free(to.data);
}

/* From the cockpit to an eye: TURN has the rows. */
static void to_eye(const GlEye *eye, const float seat[9], float turn[9], float place[3])
{
    const float metre = 0.03048f;       /* of a world unit */
    for (int row = 0; row < 3; ++row) {
        place[row] = 0;
        for (int k = 0; k < 3; ++k) place[row] -= eye->axes[3*row + k] * eye->offset[k] * metre;
        for (int col = 0; col < 3; ++col) {
            turn[3*row + col] = 0;
            for (int k = 0; k < 3; ++k) turn[3*row + col] += eye->axes[3*row + k] * seat[3*k + col];
        }
    }
}

bool cockpit_gl_glass(const GlView *v, const GlEye *eye, const float seat[9], float planes[6][3])
{
    const struct CockpitGl *c = v->cockpit;
    float turn[9], place[3];
    if (!c->glass) return false;
    const float art = (float)c->width / ART_WIDTH;
    const Panel p = {.c = c, .art = art, .size = DISTANCE / (float)c->focal * art, .shift = cockpit_art_shift(c->width)};
    Vec3 corner[6], middle = {0, 0, 0};
    to_eye(eye, seat, turn, place);
    for (int i = 0; i < 6; ++i) {
        Vec3 a = on_panel(&p, GLASS_AT[i][0], GLASS_AT[i][1], 0);
        corner[i] = vec(turn[0] * a.x + turn[1] * a.y + turn[2] * a.z + place[0],
                        turn[3] * a.x + turn[4] * a.y + turn[5] * a.z + place[1],
                        turn[6] * a.x + turn[7] * a.y + turn[8] * a.z + place[2]);
        middle = plus(middle, corner[i], 1);
    }
    for (int i = 0; i < 6; ++i) {
        Vec3 n = unit(cross(corner[i], corner[(i + 1) % 6]));
        float side = n.x * middle.x + n.y * middle.y + n.z * middle.z < 0 ? -1 : 1;
        planes[i][0] = side * n.x, planes[i][1] = side * n.y, planes[i][2] = side * n.z;
    }
    return true;
}

void cockpit_gl_draw(GlView *v, const GlEye *eye, const float seat[9], Vec3 sun, Vec3 gain, Vec3 shift, bool glass)
{
    const struct CockpitGl *c = v->cockpit;
    const float near_z = 0.02f, far_z = 20;
    float turn[9], place[3], matrix[16], at[3] = {0};
    to_eye(eye, seat, turn, place);
    for (int i = 0; i < 3; ++i) for (int k = 0; k < 3; ++k) at[i] -= turn[3*k + i] * place[k];
    float across = eye->right - eye->left, high = eye->up - eye->down;
    for (int col = 0; col < 4; ++col) {
        float x = col < 3 ? turn[col] : place[0], y = col < 3 ? turn[3 + col] : place[1];
        float z = col < 3 ? turn[6 + col] : place[2];
        float *to = matrix + 4 * col;
        to[0] = (2 * x - (eye->right + eye->left) * z) / across;
        to[1] = (2 * y - (eye->up + eye->down) * z) / high;
        to[2] = (far_z + near_z) / (far_z - near_z) * z -
                (col == 3 ? 2 * far_z * near_z / (far_z - near_z) : 0);
        to[3] = z;
    }
    v->gl.UseProgram(c->prog);
    v->gl.UniformMatrix4fv(c->u_matrix, 1, 0, matrix);
    place_part(v, 0, 0, 0);
    v->gl.Uniform3f(c->u_eye, at[0], at[1], at[2]);
    v->gl.Uniform3f(c->u_sun, sun.x, sun.y, sun.z);
    v->gl.Uniform3f(c->u_gain, gain.x, gain.y, gain.z);
    v->gl.Uniform3f(c->u_shift, shift.x, shift.y, shift.z);
    v->gl.Uniform1f(c->u_alpha, 1);
    v->gl.ActiveTexture(GL_TEXTURE0);
    v->gl.BindTexture(GL_TEXTURE_2D, tv_gl_texture(v));
    v->gl.ActiveTexture(GL_TEXTURE0 + 1);
    v->gl.BindTexture(GL_TEXTURE_2D, c->ink);
    v->gl.ActiveTexture(GL_TEXTURE0);
    v->gl.Uniform3f(c->u_ink, c->needle_colour.x, c->needle_colour.y, c->needle_colour.z);
    v->gl.Uniform1f(c->u_rows, (float)c->height / (float)c->width * COCKPIT_INK_WIDTH / COCKPIT_INK_HEIGHT);
    v->gl.Uniform1f(c->u_lift, cockpit_art_shift(c->width) * COCKPIT_INK_WIDTH / ART_WIDTH / COCKPIT_INK_HEIGHT);
    for (unsigned i = 0; i < 6; ++i)
        (i < 4 ? v->gl.EnableVertexAttribArray : v->gl.DisableVertexAttribArray)(i);
    v->gl.Clear(GL_DEPTH_BUFFER_BIT);
    v->gl.Enable(GL_DEPTH_TEST);
    draw(v, c->shape_vbo, 0, c->shape_verts - (seat[8] < -0.3f ? c->back_verts : 0));
    draw(v, c->panel_vbo, 0, c->panel_verts);
    draw(v, c->lamp_vbo, 0, c->lamp_verts);
    draw_needles(v);
    if (!glass) return;
    /* The glass of the HUD makes what is behind it darker. */
    v->gl.Enable(GL_BLEND);
    v->gl.BlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    v->gl.DepthMask(0);
    v->gl.Uniform1f(c->u_alpha, 0.125f);
    draw(v, c->panel_vbo, c->panel_verts, c->glass_verts);
    v->gl.DepthMask(1);
    v->gl.Disable(GL_BLEND);
}
