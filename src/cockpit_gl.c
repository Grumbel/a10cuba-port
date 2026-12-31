/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

/* A cockpit in 3D for the headset, in metres from the pilot's eye: right, up,
 * forward. The instruments are the game's own picture of them, on a panel with
 * depth. All else is made here. */

#include "gl_private.h"
#include "vr_protocol.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    Vec3 at, normal;
    float u, v;                 /* in the panel's picture, or u < 0 */
    Vec3 colour;                /* times the picture */
} Vert;

typedef struct {
    Vert *data;
    int count, limit;
    bool full;
} Verts;

struct CockpitGl {
    unsigned prog, shape_vbo, panel_vbo, texture;
    int u_matrix, u_eye, u_sun, u_gain, u_shift, u_alpha;
    int back_verts;             /* of the shape, the last ones */
    int shape_verts, panel_verts, glass_verts;
    int width, height, top, focal;
    float lean;
    bool window;                /* whose panel it is */
    unsigned own;               /* a texture for a panel without one */
    uint32_t outline;           /* a hash of the windows */
    /* Needles go on turning until the next step of the game. */
    unsigned needle_vbo;
    int needle_count;
    struct vr_needle needles[VR_NEEDLES];
    float from[VR_NEEDLES], by[VR_NEEDLES];     /* angles */
    uint64_t turned;            /* when they came, in ns */
    Vec3 needle_colour;
};

static const char *COCKPIT_VS =
    "#version 330 core\n"
    "layout(location=0) in vec3 a_pos;\n"
    "layout(location=1) in vec3 a_normal;\n"
    "layout(location=2) in vec2 a_uv;\n"
    "layout(location=3) in vec3 a_colour;\n"
    "uniform mat4 matrix;\n"
    "out vec3 pos, normal, colour;\n"
    "out vec2 uv;\n"
    "void main() {\n"
    "  pos = a_pos;\n"
    "  normal = a_normal;\n"
    "  uv = a_uv;\n"
    "  colour = a_colour;\n"
    "  gl_Position = matrix * vec4(a_pos, 1.0);\n"
    "}\n";

/* The picture has the light of the game, so only a little is added there. */
static const char *COCKPIT_FS =
    "#version 330 core\n"
    "in vec3 pos, normal, colour;\n"
    "in vec2 uv;\n"
    "uniform sampler2D panel;\n"
    "uniform vec3 eye, sun, gain, shift;\n"
    "uniform float alpha;\n"
    "out vec4 frag_color;\n"
    "void main() {\n"
    "  vec3 n = normalize(normal);\n"
    "  if (dot(n, eye - pos) < 0.0) n = -n;\n"
    "  float lit = max(dot(n, sun), 0.0);\n"
    "  vec3 c;\n"
    "  if (uv.x < -1.5) c = colour * (0.95 + 0.2 * lit);\n"
    "  else if (uv.x >= 0.0) c = texture(panel, uv).rgb * colour * (0.96 + 0.1 * lit);\n"
    "  else c = colour * (0.62 + 0.16 * n.y - 0.08 * n.z + 0.5 * lit) * gain + shift;\n"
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

/* A beam along a line of points. WIDE and THICK are half of its size, UP is
 * where its thickness goes. */
static void beam(Verts *to, const Vec3 *points, int count, Vec3 up, float wide, float thick,
                 Vec3 colour)
{
    Vec3 before[4];
    for (int i = 0; i < count; ++i) {
        Vec3 along = unit(plus(points[i < count - 1 ? i + 1 : i], points[i ? i - 1 : i], -1));
        Vec3 side = unit(cross(along, up)), high = cross(side, along);
        Vec3 now[4];
        for (int k = 0; k < 4; ++k)
            now[k] = plus(plus(points[i], side, k == 0 || k == 3 ? -wide : wide),
                          high, k < 2 ? -thick : thick);
        if (i) block(to, before, now, colour);
        memcpy(before, now, sizeof before);
    }
}

/* ---- The cockpit without instruments --------------------------------------- */

static const Vec3 FRAME = {0.25f, 0.21f, 0.185f}, DARK = {0.13f, 0.13f, 0.135f};
static const float SILL = -0.27f, HALF = 0.42f, CONSOLE = -0.50f, INNER = 0.25f, END = 0.57f,
                   FLOOR = -1.02f;

/* The windscreen's bow and the arch behind the seat. */
static Vec3 arch(float angle, float z, float lean, float high)
{
    return vec(HALF * cosf(angle), SILL + high * sinf(angle), z - lean * sinf(angle));
}

static void add_arch(Verts *to, float z, float lean, float high, float wide)
{
    enum { PARTS = 28 };
    Vec3 before[4];
    for (int i = 0; i <= PARTS; ++i) {
        float a = SDL_PI_F * (float)i / PARTS;
        Vec3 p = arch(a, z, lean, high), out = unit(vec(cosf(a), sinf(a), 0));
        Vec3 along = unit(vec(0, -lean * sinf(a), 1)), now[4];
        for (int k = 0; k < 4; ++k)
            now[k] = plus(plus(p, along, k == 0 || k == 3 ? -wide : wide), out, k < 2 ? 0 : 0.035f);
        if (i) block(to, before, now, FRAME);
        memcpy(before, now, sizeof before);
    }
}

static void add_canopy(Verts *to)
{
    const Vec3 up = {0, 1, 0};
    add_arch(to, 0.62f, 0.20f, 0.60f, 0.022f);
    add_arch(to, -0.85f, -0.10f, 0.62f, 0.04f);
    for (int s = -1; s <= 1; s += 2) {
        float x = (float)s;
        /* Posts of the flat pane in front, and the rails of the canopy. */
        const Vec3 post[2] = {{x*0.17f, 0.285f, 0.440f}, {x*0.215f, -0.215f, 1.42f}};
        const Vec3 rail[4] = {{x*HALF, SILL, -0.86f}, {x*HALF, SILL, 0.62f},
                              {x*0.40f, SILL + 0.005f, 0.95f}, {x*0.225f, -0.22f, 1.44f}};
        beam(to, post, 2, up, 0.016f, 0.02f, FRAME);
        beam(to, rail, 4, up, 0.026f, 0.017f, FRAME);
        /* Handles on the bow. */
        cone(to, vec(x*0.405f, -0.17f, 0.565f), vec(x*0.385f, -0.05f, 0.53f), 0.008f, 0.008f, 8, DARK);
        /* Walls. */
        flat(to, vec(x*HALF, SILL, -0.86f), vec(x*HALF, SILL, 0.95f),
             vec(x*0.44f, CONSOLE - 0.02f, 0.95f), vec(x*0.44f, CONSOLE - 0.02f, -0.86f), grey(0.27f));
        flat(to, vec(x*0.44f, CONSOLE, 0.40f), vec(x*0.44f, CONSOLE, 0.95f),
             vec(x*0.44f, FLOOR, 0.95f), vec(x*0.44f, FLOOR, 0.40f), grey(0.20f));
        flat(to, vec(x*HALF, SILL, 0.95f), vec(x*0.225f, -0.22f, 1.44f),
             vec(x*0.225f, FLOOR, 1.44f), vec(x*0.44f, FLOOR, 0.95f), grey(0.16f));
        for (int i = 0; i < 5; ++i) {
            float z = -0.60f + 0.30f * (float)i;
            box(to, x*0.425f, SILL - 0.01f, z - 0.01f, x*0.442f, CONSOLE, z + 0.01f, grey(0.31f));
        }
        cone(to, vec(x*0.405f, -0.33f, -0.80f), vec(x*0.405f, -0.33f, 0.72f), 0.008f, 0.008f, 8,
             grey(0.18f));
    }
    /* The deck below the windscreen. */
    flat(to, vec(-0.26f, -0.24f, 0.93f), vec(0.26f, -0.24f, 0.93f),
         vec(0.225f, -0.23f, 1.44f), vec(-0.225f, -0.23f, 1.44f), DARK);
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
        flat(to, vec(x*INNER, CONSOLE, -0.45f), vec(x*INNER, CONSOLE, END),
             vec(x*INNER, FLOOR, END), vec(x*INNER, FLOOR, -0.45f), grey(0.25f));
        /* Under the panel, below what the pilot sees of it. */
        flat(to, vec(x*INNER, CONSOLE, END), vec(x*0.44f, CONSOLE, END),
             vec(x*0.44f, -0.70f, 0.72f), vec(x*INNER, -0.70f, 0.72f), grey(0.30f));
        beam(to, (const Vec3[2]){{x*INNER, CONSOLE, -0.45f}, {x*INNER, CONSOLE, END}}, 2,
             vec(0, 1, 0), 0.006f, 0.005f, grey(0.46f));
    }
    for (size_t i = 0; i < SDL_arraysize(plates); ++i) {
        float x0 = 0.268f, x1 = 0.418f, side = plates[i].side;
        float z0 = plates[i].z0, z1 = plates[i].z1, top = CONSOLE + 0.006f;
        box(to, side * x0, CONSOLE, z0, side * x1, top, z1, grey(0.23f));
        for (int k = 0; k < 4; ++k)
            cone(to, vec(side * (k & 1 ? x0 + 0.007f : x1 - 0.007f), top, k & 2 ? z0 + 0.007f : z1 - 0.007f),
                 vec(side * (k & 1 ? x0 + 0.007f : x1 - 0.007f), top + 0.0015f,
                     k & 2 ? z0 + 0.007f : z1 - 0.007f), 0.0035f, 0.003f, 8, grey(0.5f));
        for (int k = 0; k < 12; ++k) {
            float x = side * (x0 + (x1 - x0) * (0.16f + 0.227f * (float)(k % 4)));
            float z = z1 - (z1 - z0) * (0.2f + 0.3f * (float)(k / 4));
            if (plates[i].what[k] == 'k') knob(to, x, top, z, 0.0085f);
            else if (plates[i].what[k] == 't') toggle(to, x, top, z, (k * 7 + (int)i) % 3 != 0);
            else box(to, x - 0.011f, top, z - 0.007f, x + 0.011f, top + 0.004f, z + 0.007f,
                     (k + i) % 3 ? grey(0.12f) : vec(0.32f, 0.10f, 0.09f));
        }
    }
    /* Throttles. */
    box(to, -0.418f, CONSOLE, 0.13f, -0.268f, CONSOLE + 0.03f, 0.42f, grey(0.20f));
    for (int k = 0; k < 2; ++k) {
        float x = -0.325f - 0.034f * (float)k;
        box(to, x - 0.004f, CONSOLE + 0.03f, 0.15f, x + 0.004f, CONSOLE + 0.031f, 0.40f, grey(0.05f));
        cone(to, vec(x, CONSOLE + 0.02f, 0.27f), vec(x, CONSOLE + 0.10f, 0.29f), 0.005f, 0.005f, 8,
             grey(0.5f));
        const Vec3 low[4] = {{x-0.014f, CONSOLE+0.095f, 0.262f}, {x+0.014f, CONSOLE+0.095f, 0.262f},
                             {x+0.014f, CONSOLE+0.095f, 0.318f}, {x-0.014f, CONSOLE+0.095f, 0.318f}};
        const Vec3 high[4] = {{x-0.012f, CONSOLE+0.150f, 0.280f}, {x+0.012f, CONSOLE+0.150f, 0.280f},
                              {x+0.012f, CONSOLE+0.142f, 0.325f}, {x-0.012f, CONSOLE+0.142f, 0.325f}};
        block(to, low, high, grey(0.15f));
    }
}

static const Vec3 SEAT = {0.22f, 0.23f, 0.19f};

static void add_stick_and_seat(Verts *to)
{
    flat(to, vec(-0.44f, FLOOR, -0.9f), vec(0.44f, FLOOR, -0.9f), vec(0.44f, FLOOR, 1.44f),
         vec(-0.44f, FLOOR, 1.44f), grey(0.17f));
    flat(to, vec(-0.24f, FLOOR, 1.42f), vec(0.24f, FLOOR, 1.42f), vec(0.225f, -0.23f, 1.42f),
         vec(-0.225f, -0.23f, 1.42f), grey(0.10f));
    /* Behind the seat. */
    box(to, -0.44f, FLOOR, -0.87f, 0.44f, SILL - 0.05f, -0.46f, grey(0.20f));
    /* Stick: a boot, the column and the grip, which leans forward. */
    cone(to, vec(0, FLOOR, 0.47f), vec(0, FLOOR + 0.12f, 0.47f), 0.075f, 0.03f, 20, DARK);
    cone(to, vec(0, FLOOR + 0.10f, 0.47f), vec(0, -0.60f, 0.40f), 0.016f, 0.014f, 14, grey(0.33f));
    cone(to, vec(0, -0.605f, 0.40f), vec(0, -0.590f, 0.40f), 0.028f, 0.024f, 16, grey(0.12f));
    cone(to, vec(0, -0.590f, 0.40f), vec(0, -0.490f, 0.415f), 0.017f, 0.020f, 16, grey(0.14f));
    cone(to, vec(0, -0.495f, 0.413f), vec(0, -0.465f, 0.405f), 0.024f, 0.021f, 16, grey(0.17f));
    cone(to, vec(0.008f, -0.466f, 0.402f), vec(0.008f, -0.458f, 0.399f), 0.005f, 0.006f, 10,
         vec(0.62f, 0.10f, 0.08f));
    cone(to, vec(-0.009f, -0.466f, 0.402f), vec(-0.009f, -0.459f, 0.399f), 0.006f, 0.005f, 10,
         grey(0.6f));
    for (int s = -1; s <= 1; s += 2) {
        float x = (float)s;
        /* Pedals. */
        box(to, x*0.07f, -0.90f, 1.02f, x*0.17f, -0.76f, 1.04f, grey(0.22f));
        cone(to, vec(x*0.12f, -0.83f, 1.03f), vec(x*0.12f, -0.70f, 1.35f), 0.01f, 0.01f, 8, grey(0.25f));
        /* Sides of the seat with their handles. */
        box(to, x*0.205f, -0.80f, -0.34f, x*0.235f, -0.585f, 0.16f, grey(0.24f));
        cone(to, vec(x*0.22f, -0.59f, 0.10f), vec(x*0.22f, -0.54f, 0.155f), 0.009f, 0.009f, 10,
             vec(0.75f, 0.62f, 0.08f));
    }
    box(to, -0.205f, -0.78f, -0.30f, 0.205f, -0.66f, 0.17f, SEAT);
}

/* The back of the seat. The game's view to the rear leaves it out, as it would
 * hide all. */
static void add_seat_back(Verts *to)
{
    for (int s = -1; s <= 1; s += 2) {
        float x = (float)s;
        box(to, x*0.15f, -0.55f, -0.40f, x*0.20f, 0.10f, -0.33f, grey(0.24f));
    }
    box(to, -0.205f, -0.70f, -0.38f, 0.205f, -0.08f, -0.30f, SEAT);
    box(to, -0.12f, -0.09f, -0.37f, 0.12f, 0.16f, -0.24f, DARK);
    box(to, -0.24f, -0.80f, -0.46f, 0.24f, 0.24f, -0.38f, grey(0.24f));
}

/* ---- The instrument panel -------------------------------------------------- */

/* In pixels of the largest art. Round things have a radius in W, others half
 * of their size. Depth is in mm, negative ones stand out. */
static const struct { float x, y, w, h, depth; } parts[] = {
    /* Dials. */
    {318, 83, 42, 0, 9}, {834, 84, 42, 0, 9},
    {377.5f, 587.5f, 87, 0, 11}, {393.5f, 771.5f, 76, 0, 11}, {589, 730.5f, 80, 0, 14},
    {229, 781.5f, 70, 0, 9}, {76.5f, 779, 69, 0, 9}, {803.5f, 587.5f, 83, 0, 11},
    {798, 774.5f, 83, 0, 11}, {590, 970.5f, 85, 0, 11}, {1047, 1091, 82, 0, 11},
    {778, 932, 52, 0, 7}, {883, 932, 52, 0, 7}, {991.5f, 932, 52, 0, 7}, {1096.5f, 932, 52, 0, 7},
    {778, 1037, 52, 0, 7}, {883, 1037, 52, 0, 7}, {778, 1141.5f, 52, 0, 7}, {883, 1141.5f, 52, 0, 7},
    /* Knobs and round buttons. */
    {265.5f, 425, 22, 0, -9}, {201, 580, 29, 0, -13}, {98, 582, 17, 0, -4}, {304.5f, 522, 11, 0, -10},
    {666.5f, 826, 16, 0, -11}, {734.5f, 842.5f, 11, 0, -10}, {513, 1048.5f, 16, 0, -11},
    {667.5f, 1048.5f, 16, 0, -11}, {551.5f, 1106, 22, 0, -8}, {128, 1152.5f, 21, 0, -12},
    {243.5f, 1153.5f, 29, 0, -9}, {237.5f, 1167, 19, 0, -16}, {363, 1154, 21, 0, -12},
    /* Handles, buttons and lamps. */
    {401.3f, 419, 67.5f, 28, -12}, {581.5f, 419, 68, 28, -12}, {764, 416.5f, 67.5f, 28, -12},
    {47, 667, 19.5f, 20, -4}, {93, 667, 19.5f, 20, -4}, {139, 667, 19.5f, 20, -4},
    {185, 667, 19.5f, 20, -4}, {231, 667, 19.5f, 20, -4},
    {510, 529, 19.5f, 19.5f, -4}, {551, 529, 19.5f, 19.5f, -4}, {592, 529, 19.5f, 19.5f, -4},
    {633, 529, 19.5f, 19.5f, -4}, {674, 529, 19.5f, 19.5f, -4},
    {510, 582.5f, 19.5f, 19.5f, -4}, {551, 582.5f, 19.5f, 19.5f, -4}, {592, 582.5f, 19.5f, 19.5f, -4},
    {633, 582.5f, 19.5f, 19.5f, -4}, {674, 582.5f, 19.5f, 19.5f, -4},
    {373.3f, 463, 38.5f, 15.5f, -3}, {457.3f, 463, 38.5f, 15.5f, -3},
    {713.3f, 463.3f, 38, 15.5f, -3}, {797, 463.3f, 38, 15.5f, -3}, {261, 490.5f, 13, 15, -3},
    {960.3f, 541, 39, 16.5f, -3}, {1044.3f, 541, 38.5f, 16.5f, -3},
    {960.3f, 584.5f, 39, 16.5f, -3}, {1044.3f, 584.5f, 38.5f, 16.5f, -3},
    {180, 955, 25, 25.5f, -3}, {237, 955, 25, 25.5f, -3}, {294, 955, 25, 25.5f, -3},
    {46, 1058, 26, 26, -3}, {102, 1058, 26, 26, -3}, {158, 1058, 26, 26, -3}, {214, 1058, 26, 26, -3},
    {270, 1058, 26, 26, -3}, {326, 1058, 26, 26, -3}, {382, 1058, 26, 26, -3}, {438, 1058, 26, 26, -3},
};
static const struct { float x0, y0, x1, y1, corner, depth; } TV = {904.5f, 619, 1138.5f, 853, 31, 10};
/* The art's own size, the row where the lower part begins, which leans to the
 * pilot, and the end of the frame of the HUD. */
enum { ART_WIDTH = 1152, FOLD = 868, HUD_END = 377 };
static const float LEAN = 0.42f, DISTANCE = 0.75f;

typedef struct {
    const struct CockpitGl *c;
    float size, art;            /* metres and pixels of the picture for one of the largest art */
    unsigned char *solid;       /* 1: panel, 2: cut out for a dial */
} Panel;

/* From the largest art, and a height above it in metres. */
static Vec3 on_panel(const Panel *p, float x, float y, float height)
{
    float top = (float)p->c->top / p->art, down = fmaxf(0, y - FOLD) * p->size;
    float flat_y = (top - fminf(y, FOLD)) * p->size, s = sinf(p->c->lean), c = cosf(p->c->lean);
    Vec3 at = {(x - ART_WIDTH / 2.0f) * p->size, flat_y, DISTANCE};
    return y > FOLD ? plus(vec(at.x, at.y - down * c, at.z - down * s), vec(0, s, -c), height)
                    : plus(at, vec(0, 0, -1), height);
}

static Vert art_vert(const Panel *p, float x, float y, float height, float level)
{
    Vec3 n = y > FOLD ? vec(0, sinf(p->c->lean), -cosf(p->c->lean)) : vec(0, 0, -1);
    return (Vert){on_panel(p, x, y, height), n, x * p->art / (float)p->c->width,
                  y * p->art / (float)p->c->height, grey(level)};
}

static void add_round(Verts *to, const Panel *p, float x, float y, float r, float height)
{
    enum { SIDES = 40 };
    Vert middle = art_vert(p, x, y, height, 1), last[4];
    for (int i = 0; i <= SIDES; ++i) {
        float t = 2 * SDL_PI_F * (float)i / SIDES, cx = cosf(t), cy = sinf(t);
        Vert now[4];
        if (height < 0) {
            /* A dial, its wall and a ring around it. The dial goes on a little
             * below the wall. */
            now[0] = art_vert(p, x + cx * r, y + cy * r, height, 1);
            now[1] = now[0];
            now[2] = art_vert(p, x + cx * r, y + cy * r, 0.0022f, 1);
            now[3] = art_vert(p, x + cx * (r + 3.5f), y + cy * (r + 3.5f), 0, 1);
            for (int k = 1; k < 4; ++k) {
                now[k].u = -1;
                now[k].colour = grey(k == 1 ? 0.07f : 0.24f);
                now[k].normal = k == 3 ? plus(now[k].normal, vec(cx, -cy, 0), 0.8f) : vec(-cx, cy, 0);
            }
            now[1].at = on_panel(p, x + cx * r, y + cy * r, height);
        } else {
            /* A knob has the colour of its edge at the sides. */
            now[0] = art_vert(p, x + cx * r, y + cy * r, height, 1);
            now[1] = art_vert(p, x + cx * r, y + cy * r, height, 0.75f);
            now[2] = art_vert(p, x + cx * (r + 1), y + cy * (r + 1), 0, 0.5f);
            now[2].u = now[1].u, now[2].v = now[1].v;
            now[3] = now[2];
        }
        if (i) {
            put(to, middle), put(to, last[0]), put(to, now[0]);
            put_quad(to, last[1], now[1], now[2], last[2]);
            if (height < 0) put_quad(to, last[2], now[2], now[3], last[3]);
        }
        memcpy(last, now, sizeof last);
    }
}

/* A plate over or under the panel, with walls to it. */
static void add_plate(Verts *to, const Panel *p, const float (*corners)[2], int count, float height)
{
    for (int i = 0; i < count; ++i) {
        const float *a = corners[i], *b = corners[(i + 1) % count];
        Vert high[2] = {art_vert(p, a[0], a[1], height, 1), art_vert(p, b[0], b[1], height, 1)};
        if (i > 0 && i < count - 1)
            put(to, art_vert(p, corners[0][0], corners[0][1], height, 1)), put(to, high[0]), put(to, high[1]);
        Vert low[2] = {art_vert(p, a[0], a[1], 0, 0.45f), art_vert(p, b[0], b[1], 0, 0.45f)};
        for (int k = 0; k < 2; ++k) {
            high[k].colour = grey(0.7f);
            low[k].u = high[k].u, low[k].v = high[k].v;
            if (height > 0) continue;
            high[k].u = low[k].u = -1;
            high[k].colour = grey(0.07f), low[k].colour = grey(0.24f);
        }
        put_quad(to, high[0], high[1], low[1], low[0]);
    }
}

static bool in_dial(float x, float y)
{
    for (size_t i = 0; i < SDL_arraysize(parts); ++i) {
        if (parts[i].h > 0 || parts[i].depth < 0) continue;
        float dx = x - parts[i].x, dy = y - parts[i].y, r = parts[i].w + 1;
        if (dx * dx + dy * dy < r * r) return true;
    }
    float left = x - TV.x0, right = TV.x1 - x, up = y - TV.y0, down = TV.y1 - y;
    return fminf(left, right) > 0 && fminf(up, down) > 0 &&
           fminf(left, right) + fminf(up, down) > TV.corner;
}

/* All pixels of a KIND, joined to rectangles. */
static void add_sheet(Verts *to, const Panel *p, int kind)
{
    typedef struct { int x0, x1, y; } Run;
    int w = p->c->width, h = p->c->height, open = 0, fold = (int)(FOLD * p->art);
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
                if (i < count && y != fold && r.x0 == next[i].x0 && r.x1 == next[i].x1) {
                    next[i].y = r.y;
                    continue;
                }
                float x0 = (float)r.x0 / p->art, x1 = (float)r.x1 / p->art;
                float y0 = (float)r.y / p->art, y1 = (float)y / p->art;
                /* The row of the fold belongs to both parts. */
                put_quad(to, art_vert(p, x0, y0, 0, 1), art_vert(p, x1, y0, 0, 1),
                         art_vert(p, x1, y1, 0, 1), art_vert(p, x0, y1, 0, 1));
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

static void add_edges(Verts *to, const Panel *p)
{
    enum { AROUND = 4 };
    int w = p->c->width, h = p->c->height;
#define SOLID(X, Y) ((X) >= 0 && (X) < w && (Y) >= 0 && (Y) < h && (p->solid[(Y) * w + (X)] & 3))
    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
        if (!SOLID(x, y)) continue;
        static const signed char way[4][2] = {{0,-1}, {1,0}, {0,1}, {-1,0}};
        for (int k = 0; k < 4; ++k) {
            if (SOLID(x + way[k][0], y + way[k][1])) continue;
            float nx = 0, ny = 0;
            for (int i = -AROUND; i <= AROUND; ++i) for (int j = -AROUND; j <= AROUND; ++j)
                if (!SOLID(x + i, y + j)) nx += (float)i, ny += (float)j;
            /* Two corners of the pixel's side. */
            float x0 = (float)(x + (k == 1 || k == 2)), y0 = (float)(y + (k == 2 || k == 3));
            float x1 = (float)(x + (k == 0 || k == 1)), y1 = (float)(y + (k == 1 || k == 2));
            x0 /= p->art, x1 /= p->art, y0 /= p->art, y1 /= p->art;
            Vert v = {.normal = unit(vec(nx, -ny, 0)), .u = -1, .colour = grey(0.17f)};
            Vert q[4] = {v, v, v, v};
            q[0].at = on_panel(p, x0, y0, 0), q[1].at = on_panel(p, x1, y1, 0);
            q[2].at = behind(p, x1, y1), q[3].at = behind(p, x0, y0);
            put_quad(to, q[0], q[1], q[2], q[3]);
        }
    }
#undef SOLID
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

static void build_panel(GlView *v, const uint32_t *pixels)
{
    struct CockpitGl *c = v->cockpit;
    int w = c->width, h = c->height;
    Verts to = {0};
    Panel p = {.c = c, .art = (float)w / ART_WIDTH, .size = DISTANCE / (float)c->focal * (float)w / ART_WIDTH,
               .solid = malloc((size_t)w * (size_t)h)};
    c->panel_verts = c->glass_verts = 0;
    if (!p.solid) return;
    for (int i = 0; i < w * h; ++i) {
        unsigned alpha = pixels[i] >> 24;
        float x = ((float)(i % w) + 0.5f) / p.art, y = ((float)(i / w) + 0.5f) / p.art;
        p.solid[i] = alpha == 255 ? in_dial(x, y) ? 2 : 1 : alpha ? 4 : 0;
    }
    add_sheet(&to, &p, 1);
    add_edges(&to, &p);
    for (size_t i = 0; i < SDL_arraysize(parts); ++i) {
        float x = parts[i].x, y = parts[i].y, a = parts[i].w, b = parts[i].h;
        float height = -parts[i].depth / 1000;
        if (!b) add_round(&to, &p, x, y, a, height);
        else add_plate(&to, &p, (const float[4][2]){{x-a, y-b}, {x+a, y-b}, {x+a, y+b}, {x-a, y+b}},
                       4, height);
    }
    float n = TV.corner, x0 = TV.x0, y0 = TV.y0, x1 = TV.x1, y1 = TV.y1;
    add_plate(&to, &p, (const float[8][2]){{x0+n, y0}, {x1-n, y0}, {x1, y0+n}, {x1, y1-n},
                                           {x1-n, y1}, {x0+n, y1}, {x0, y1-n}, {x0, y0+n}},
              8, -TV.depth / 1000);
    /* What holds the panel. */
    float bottom = (float)h / p.art;
    Vec3 low = on_panel(&p, 0, bottom, -0.03f);
    for (int s = -1; s <= 1; s += 2)
        flat(&to, vec((float)s * 0.27f, SILL - 0.02f, 0.785f), vec((float)s * 0.43f, SILL - 0.02f, 0.785f),
             vec((float)s * 0.44f, low.y - 0.05f, low.z + 0.026f), vec((float)s * 0.27f, low.y - 0.05f, low.z + 0.026f),
             grey(0.22f));
    flat(&to, vec(-0.31f, low.y, low.z), vec(0.31f, low.y, low.z), vec(0.31f, low.y - 0.02f, 0.9f),
         vec(-0.31f, low.y - 0.02f, 0.9f), grey(0.18f));
    int solid = to.count;
    add_sheet(&to, &p, 4);
    int all = upload(v, c->panel_vbo, &to);
    c->panel_verts = all ? solid : 0;
    c->glass_verts = all ? all - solid : 0;
    free(p.solid);
}

/* ---- Needles --------------------------------------------------------------- */

/* The game takes a step in 50 ms. A little more, as steps can be late. */
static float turned(const struct CockpitGl *c)
{
    return fminf(1, (float)(SDL_GetTicksNS() - c->turned) / 60e6f);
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
    uint32_t rgb = panel->needle_colour;
    c->needle_colour = vec((float)(rgb & 255) / 255, (float)(rgb >> 8 & 255) / 255,
                           (float)(rgb >> 16 & 255) / 255);
}

/* How far below the panel the instrument at a place is, in metres. */
static float dial_height(float x, float y)
{
    for (size_t i = 0; i < SDL_arraysize(parts); ++i) {
        float dx = x - parts[i].x, dy = y - parts[i].y, r = parts[i].w;
        if (!parts[i].h && parts[i].depth > 0 && dx * dx + dy * dy < r * r) return -parts[i].depth / 1000;
    }
    return 0;
}

/* A needle has a ridge, gets thin at the end, and turns on a cap. */
static void add_needle(Verts *to, const Panel *p, const struct vr_needle *n, float angle, Vec3 colour)
{
    float cx = (float)n->x / p->art, cy = (float)n->y / p->art, dx = cosf(angle), dy = sinf(angle);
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

/* ---- Drawing --------------------------------------------------------------- */

int cockpit_gl_open(GlView *v)
{
    struct CockpitGl *c = calloc(1, sizeof *c);
    if (!c) return -1;
    v->cockpit = c;
    if (gl_link(v, COCKPIT_VS, COCKPIT_FS, NULL, 0, &c->prog) != 0) return -1;
    v->gl.UseProgram(c->prog);
    v->gl.Uniform1i(gl_uniform(v, c->prog, "panel"), 0);
    c->u_matrix = gl_uniform(v, c->prog, "matrix");
    c->u_eye = gl_uniform(v, c->prog, "eye");
    c->u_sun = gl_uniform(v, c->prog, "sun");
    c->u_gain = gl_uniform(v, c->prog, "gain");
    c->u_shift = gl_uniform(v, c->prog, "shift");
    c->u_alpha = gl_uniform(v, c->prog, "alpha");
    v->gl.GenBuffers(1, &c->shape_vbo);
    v->gl.GenBuffers(1, &c->panel_vbo);
    v->gl.GenBuffers(1, &c->needle_vbo);
    Verts shape = {0};
    add_canopy(&shape);
    add_consoles(&shape);
    add_stick_and_seat(&shape);
    int front = shape.count;
    add_seat_back(&shape);
    c->back_verts = shape.count - front;
    c->shape_verts = upload(v, c->shape_vbo, &shape);
    return gl_ok(v, "cockpit setup");
}

void cockpit_gl_close(GlView *v)
{
    struct CockpitGl *c = v->cockpit;
    if (!c) return;
    if (c->shape_vbo) v->gl.DeleteBuffers(1, &c->shape_vbo);
    if (c->panel_vbo) v->gl.DeleteBuffers(1, &c->panel_vbo);
    if (c->own) v->gl.DeleteTextures(1, &c->own);
    if (c->needle_vbo) v->gl.DeleteBuffers(1, &c->needle_vbo);
    if (c->prog) v->gl.DeleteProgram(c->prog);
    free(c);
    v->cockpit = NULL;
}

static unsigned own_texture(GlView *v, const GlPanel *panel)
{
    struct CockpitGl *c = v->cockpit;
    if (!c->own) v->gl.GenTextures(1, &c->own);
    v->gl.ActiveTexture(GL_TEXTURE0);
    v->gl.BindTexture(GL_TEXTURE_2D, c->own);
    v->gl.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, panel->width, panel->height, 0, GL_RGBA,
                     GL_UNSIGNED_BYTE, panel->pixels);
    v->gl.GenerateMipmap(GL_TEXTURE_2D);
    v->gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    v->gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    v->gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    v->gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return c->own;
}

void cockpit_gl_panel(GlView *v, const GlPanel *panel)
{
    struct CockpitGl *c = v->cockpit;
    uint32_t hash = 2166136261u;
    /* Some of the pixels are enough to see that it is another one. Windows
     * can have text, which changes nothing here. */
    for (int i = 0; i < panel->width * panel->height; i += 7)
        hash = (hash ^ (panel->pixels[i] >> 24 == 255)) * 16777619u;
    c->texture = panel->texture ? panel->texture : own_texture(v, panel);
    take_needles(c, panel);
    if (hash == c->outline && panel->width == c->width && panel->height == c->height &&
        panel->top == c->top && panel->focal == c->focal && panel->window == c->window) return;
    c->window = panel->window;
    c->lean = panel->window ? 0 : LEAN;
    c->outline = hash;
    c->width = panel->width;
    c->height = panel->height;
    c->top = panel->top;
    c->focal = panel->focal;
    build_panel(v, panel->pixels);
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

static void draw_needles(GlView *v)
{
    struct CockpitGl *c = v->cockpit;
    Verts to = {0};
    float art = (float)c->width / ART_WIDTH, part = turned(c);
    Panel p = {.c = c, .art = art, .size = DISTANCE / (float)c->focal * art};
    for (int i = 0; i < c->needle_count; ++i)
        if (c->needles[i].length)
            add_needle(&to, &p, &c->needles[i], c->from[i] + part * c->by[i], c->needle_colour);
    if (to.count) draw(v, c->needle_vbo, 0, upload(v, c->needle_vbo, &to));
    else free(to.data);
}

void cockpit_gl_draw(GlView *v, const GlEye *eye, const float seat[9], Vec3 sun, Vec3 gain, Vec3 shift)
{
    const struct CockpitGl *c = v->cockpit;
    const float near_z = 0.02f, far_z = 20, metre = 0.03048f;       /* of a world unit */
    float turn[9], place[3], matrix[16], at[3] = {0};
    for (int row = 0; row < 3; ++row) {
        place[row] = 0;
        for (int k = 0; k < 3; ++k) place[row] -= eye->axes[3*row + k] * eye->offset[k] * metre;
        for (int col = 0; col < 3; ++col) {
            turn[3*row + col] = 0;
            for (int k = 0; k < 3; ++k) turn[3*row + col] += eye->axes[3*row + k] * seat[3*k + col];
        }
    }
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
    v->gl.Uniform3f(c->u_eye, at[0], at[1], at[2]);
    v->gl.Uniform3f(c->u_sun, sun.x, sun.y, sun.z);
    v->gl.Uniform3f(c->u_gain, gain.x, gain.y, gain.z);
    v->gl.Uniform3f(c->u_shift, shift.x, shift.y, shift.z);
    v->gl.Uniform1f(c->u_alpha, 1);
    v->gl.ActiveTexture(GL_TEXTURE0);
    v->gl.BindTexture(GL_TEXTURE_2D, c->texture);
    for (unsigned i = 0; i < 6; ++i)
        (i < 4 ? v->gl.EnableVertexAttribArray : v->gl.DisableVertexAttribArray)(i);
    v->gl.Clear(GL_DEPTH_BUFFER_BIT);
    v->gl.Enable(GL_DEPTH_TEST);
    draw(v, c->shape_vbo, 0, c->shape_verts - (seat[8] < -0.3f ? c->back_verts : 0));
    draw(v, c->panel_vbo, 0, c->panel_verts);
    draw_needles(v);
    /* The glass of the HUD, where the picture is black. */
    v->gl.Enable(GL_BLEND);
    v->gl.BlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    v->gl.DepthMask(0);
    v->gl.Uniform1f(c->u_alpha, 0.125f);
    draw(v, c->panel_vbo, c->panel_verts, c->glass_verts);
    v->gl.DepthMask(1);
    v->gl.Disable(GL_BLEND);
}
