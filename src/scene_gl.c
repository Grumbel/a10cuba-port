/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "gl_private.h"
#include "live_frame.h"
#include "scene_frame.h"
#include "scene_motion.h"
#include "shadow_volume.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    float x, y, z, nx, ny, nz, colour, flags;
} SceneVert;
enum { VERT_LIT = 1, VERT_BOTH_SIDES = 2, VERT_POINT = 4 /* times the size in pixels */,
       VERT_ON_FACE = 16 };

typedef struct {
    unsigned vbo;
    int triangle_verts, points;
    float radius;               /* around the origin of the model */
    struct shadow_mesh shadow;  /* what the sun does not go through */
} SceneMesh;

typedef struct {
    int mesh, kind;
    uint32_t identity;
    float axes[9], place[3];    /* the position relative to the last camera */
    float old_axes[9], old_place[3];    /* a step before, also to the last camera */
    int own;                    /* SCENE_OWN or SCENE_OWN_LOAD */
    bool unseen;                /* only its shadow is to be drawn */
    int whole;                  /* the object it is a part of, or -1 */
    /* Of a part in the space of its whole, now and a step ago. Of the own aircraft
     * from its seat, from the eye in its own space. */
    struct scene_rigid rigid, old_rigid;
    struct scene_track track;   /* of all others, and what to add to the place */
    float fix[3], old_fix[3];
} SceneObject;

struct SceneGl {
    unsigned prog, colour_tex;
    /* The volumes of all shadows at TIME, from the camera in the axes of the world. */
    unsigned shadow_prog, shadow_vbo;
    int u_shadow_model, u_shadow_focal, u_shadow_origin, u_shadow_scale, u_shade, u_specks, u_spot, u_spot_height;
    struct shadow_volume shadow;
    bool shadow_ready;
    Vec3 lens[3];               /* the uniforms origin, focal and scale */
    const uint32_t *colour_words;       /* while reading a message */
    int u_model, u_hull, u_haze, u_height, u_mark, u_focal, u_origin, u_scale, u_sun, u_gain, u_shift, u_glow_gain, u_glow_shift, u_air, u_bias, u_points,
        u_world, u_place, u_blue, u_sky_top, u_glow, u_day_sun, u_through[3], u_glass, u_glass2;
    SceneMesh meshes[SCENE_SLOTS];
    SceneObject *objects, *before;      /* of the last two messages */
    int count, count_before;
    int seat;                   /* the object with SCENE_OWN, or -1 */
    bool inside;                /* a view from the seat */
    unsigned sky_vbo;
    int sky_verts, sun_verts, ground_verts;     /* one after the other */
    Vec3 air, blue, hill_air;   /* what distant things fade to, and near ones */
    Vec3 sky_top, sunshine;     /* the light around the sun */
    bool smooth_sky;            /* it is not the inside of a cloud */
    float hill_haze;            /* and how much hills do */
    float camera[9], old_camera[9], sun[3];
    int32_t place[3];
    float step[3];              /* from the last camera to the one before */
    float moved[3];             /* the same, or 0 after a jump */
    struct scene_clock clock;
    float time;                 /* 1 is the last message, 0 the one before */
    float eye_camera[9], eye_moved[3];  /* at TIME */
    const GlEye *eye;           /* while drawing for the headset */
    Vec3 gain[4], shift[4];     /* as at SCENE_TINT: in the open, behind glass, glowing */
    float infrared;             /* how much of it is behind glass, 0 to 1 */
    /* For building a mesh. */
    Mesh faces;
    int vcap, tcap;
};

/* Depth is logarithmic: 24 bits then separate surfaces a few inches apart on
 * the horizon as well as in front of the nose. */
static const char *SCENE_VS =
    "#version 330 core\n"
    "layout(location=0) in vec3 a_pos;\n"
    "layout(location=1) in vec3 a_normal;\n"
    "layout(location=2) in vec2 a_face;\n"
    "uniform mat4 model;\n"
    "uniform vec3 focal, origin, scale, sun, day_sun, gain, shift, glow_gain, glow_shift;\n"
    "uniform float points, shade;\n"
    "uniform sampler2D colours;\n"
    "uniform mat4 world;\n"          /* from the eye, only turned */
    "out vec3 ray;\n"
    "flat out vec3 colour;\n"
    "flat out int both_sides;\n"
    "out vec3 eye, local;\n"
    "flat out float glow, above;\n"
    "flat out vec3 facing;\n"       /* in the world */
    "out float side;\n"
    "void main() {\n"
    "  int flags = int(a_face.y);\n"
    "  vec3 normal = mat3(model) * a_normal;\n"
    "  local = a_pos;\n"
    "  eye = (model * vec4(a_pos, 1.0)).xyz;\n"
    "  ray = mat3(world) * eye;\n"
    "  facing = abs(mat3(world) * normal);\n"
    "  side = dot(normal, eye);\n"
    "  both_sides = (flags & 2) | (flags >> 2 & 3);\n"
    "  above = (flags & 16) != 0 ? 0.998 : 1.0;\n"
    "  vec4 base = texelFetch(colours, ivec2(int(a_face.x), 0), 0);\n"
    "  bool glows = base.a < 0.2;\n"
    "  glow = !glows ? 0.0 : base.a > 0.0 ? 2.0 : 1.0;\n"
    "  bool lit = (flags & 1) != 0 && base.a > 0.9;\n"
    "  float light = max(lit ? dot(a_normal, sun) : day_sun.y, 0.0);\n"
    "  if (lit) base.rgb *= 0.5 + 0.5 * light;\n"
    /* What faces away from the sun looks alike in a shadow, so that a volume may
     * begin anywhere on it. Where the sun was missing the shade is deeper. */
    "  if (shade > 0.5 && !glows) base.rgb *= (0.5 - 0.15 * min(3.0 * light, 1.0)) / (0.5 + 0.5 * light);\n"
    "  colour = base.rgb * (glows ? glow_gain : gain) + (glows ? glow_shift : shift);\n"
    "  vec2 xy = eye.xy * focal.xy + origin.xy * eye.z;\n"
    "  gl_Position = vec4(xy * scale.xy + vec2(-eye.z, eye.z), eye.z - 2.0 * focal.z, eye.z);\n"
    "  float size = float(flags >> 2 & 3);\n"
    "  if (size > 2.5) size = eye.z < 4001.0 ? 3.0 : eye.z < 9001.0 ? 2.0 : 1.0;\n"
    "  gl_PointSize = max(size * points, 1.0);\n"
    "}\n";

/* Haze lies on the ground: a part of it gets thinner by e each 1.2 km. Less
 * blue than red comes through, but the light it adds is blue, and only over a
 * long way that of the horizon. HAZE below 0 stands for a way through the air:
 * -1 as far as the surface, -2 out of it. */
static const char *SCENE_FS =
    "#version 330 core\n"
    "flat in vec3 colour;\n"
    "flat in int both_sides;\n"
    "in vec3 eye, local, ray;\n"
    "flat in float glow, above;\n"
    "flat in vec3 facing;\n"
    "in float side;\n"
    "uniform vec3 air, blue, sky_top, sunshine, day_sun;\n"
    "uniform float bias, haze, place;\n" /* PLACE: height of the eye */
    "uniform float height;\n"         /* over the ground, for its bands */
    "uniform float hull;\n"           /* 1: the own aircraft from its seat */
    "uniform float specks;\n"         /* 1: this is land */
    "uniform vec3 spot;\n"           /* of the eye in the pattern of specks */
    "uniform float spot_height;\n"   /* of that eye over the ground */
    "uniform float mark;\n"           /* taken from the alpha of glowing colours */
    "uniform mat4 through, through_glow, through_lamp;\n"     /* to a colour behind glass */
    /* That is where a way from the eye is inside of all planes: rows. */
    "uniform mat4 glass, glass2;\n"
    "out vec4 frag_color;\n"
    "vec3 around_sun(vec3 c, vec3 way, float much) {\n"
    "  float near = max(dot(way, day_sun), 0.0);\n"
    "  much *= sunshine.r * (0.30 * pow(near, 6.0) + 0.45 * pow(near, 60.0));\n"
    "  return mix(c, max(c, 1.1 * sunshine), much);\n"
    "}\n"
    "float thickness(float range, float low, float high) {\n"
    "  const float scale = 40000.0;\n"
    "  float a = max(low, 0.0) / scale, b = max(high, 0.0) / scale, d = b - a;\n"
    "  float mean = abs(d) < 1e-3 ? exp(-0.5 * (a + b)) : (exp(-a) - exp(-b)) / d;\n"
    "  range *= range / (range + 12000.0);\n"      /* none in front of the nose */
    "  return 2.6e-6 * range * (0.3 + 0.7 * mean);\n"
    "}\n"
    "vec3 through_air(vec3 c, float range, vec3 way) {\n"
    "  float thick = thickness(range, place, place + way.y * range);\n"
    "  vec3 clear = exp(-thick * vec3(0.85, 1.0, 1.2));\n"
    "  vec3 light = around_sun(mix(blue, air, 1.0 - exp(-0.7 * thick)), way, 1.0);\n"
    "  return c * clear + light * (1.0 - clear);\n"
    "}\n"
    "vec3 sky(vec3 way) {\n"
    "  float up = max(way.y, 0.0), low = exp(-up / 0.045);\n"
    "  vec3 c = mix(sky_top * mix(vec3(1.0), vec3(0.86, 0.92, 0.98), up), air, low);\n"
    /* Less than a step of the screen, against rings in the gradient. */
    "  float grain = fract(52.9829 * fract(dot(gl_FragCoord.xy, vec2(0.06711, 0.00584)))) - 0.5;\n"
    "  return around_sun(c, way, 0.6 + 0.4 * low) + grain / 255.0;\n"
    "}\n"
    /* Dots that lie on the land, at most one in each square of 27 m, a little darker or
     * brighter than it. WAY leads there from the eye. A slope has them as seen from
     * above, and a cliff from the side. */
    "float speck(vec3 way) {\n"
    "  const float cell = 896.0;\n"
    "  vec3 dx = dFdx(way), dy = dFdy(way), p = spot + way;\n"
    "  vec2 at = p.xz, ax = dx.xz, ay = dy.xz;\n"
    "  if (facing.x > max(facing.y, facing.z)) at = p.zy, ax = dx.zy, ay = dy.zy;\n"
    "  else if (facing.z > facing.y) at = p.xy, ax = dx.xy, ay = dy.xy;\n"
    "  float range = length(way), clear = 1.0 - smoothstep(12000.0, 36000.0, range);\n"
    "  if (clear <= 0.0) return 0.0;\n"
    "  ivec2 n = ivec2(floor(at / cell)) & 1023;\n"
    "  uint h = uint(n.x | n.y << 10) * 2654435761u;\n"
    "  h = (h ^ h >> 15) * 2246822519u;\n"
    "  h = (h ^ h >> 13) * 3266489917u;\n"
    "  h ^= h >> 16;\n"
    "  vec4 dice = vec4(h & 255u, h >> 8 & 255u, h >> 16 & 255u, h >> 24) / 255.0;\n"
    "  vec2 off = (fract(at / cell) - 0.15 - 0.7 * dice.xy) * cell;\n"
    /* From far away they are larger, or there would be nothing to see. */
    "  float size = max(5.0 + 8.0 * dice.z, 0.0016 * range), far = length(off);\n"
    /* How much of the pixel it covers, so that it does not flicker far away. */
    "  vec2 to = off / max(far, 1e-3);\n"
    "  float pixel = max(length(vec2(dot(to, ax), dot(to, ay))), 1e-3);\n"
    "  float cover = clamp((size - far) / pixel + 0.5, 0.0, 1.0) * min(2.0 * size / pixel, 1.0);\n"
    "  return cover * clear * (dice.w < 0.45 ? -0.22 : dice.w < 0.8 ? 0.19 : 0.0);\n"
    "}\n"
    "void main() {\n"
    "  float grain = 0.0;\n"
    "  if (specks > 0.5) grain = speck(height > 0.0 ? ray * (spot_height / max(-ray.y, 1e-6)) : ray);\n"
    "  if (both_sides == 0 && side >= 0.0) discard;\n"
    /* The game's A-10 has the pilot's head above its canopy. Leave out canopy, pilot and
     * the edge around them: the cockpit is there instead. */
    "  if (hull > 0.5 && local.y > 9.0 && abs(local.z - 170.0) < 52.0) discard;\n"
    "  vec3 way = normalize(ray), c = glow > 0.0 ? colour : colour * (1.0 + grain);\n"
    "  if (haze < -1.5) c = sky(way);\n"
    "  else if (haze >= 0.0) c = mix(c, air, haze);\n"
    "  else c = through_air(c, height > 0.0 ? height / max(-way.y, 1e-6) : length(ray), way);\n"
    "  if (all(greaterThan(eye * mat3(glass), vec3(0.0))) && all(greaterThan(eye * mat3(glass2), vec3(0.0))))\n"
    "    c = ((glow > 1.5 ? through_lamp : glow > 0.5 ? through_glow : through) * vec4(c, 1.0)).rgb;\n"
    "  frag_color = vec4(c, 1.0 - mark * glow);\n"
    /* The ground is a band around the eye: find where it really is. */
    "  float far = height > 0.0 ? eye.z * height / max(-ray.y, 1e-6) : eye.z;\n"
    "  gl_FragDepth = log2(1.0 + far * bias * above) / 24.0;\n"
    "}\n";

/* The volumes end up only in the stencil. A little too far, so that they begin
 * behind the faces that throw the shadows. */
static const char *SHADOW_VS =
    "#version 330 core\n"
    "layout(location=0) in vec3 a_pos;\n"
    "uniform mat4 model;\n"
    "uniform vec3 focal, origin, scale;\n"
    "out float depth;\n"
    "void main() {\n"
    "  vec3 eye = (model * vec4(a_pos, 1.0)).xyz;\n"
    "  vec2 xy = eye.xy * focal.xy + origin.xy * eye.z;\n"
    "  depth = eye.z;\n"
    "  gl_Position = vec4(xy * scale.xy + vec2(-eye.z, eye.z), eye.z - 2.0 * focal.z, eye.z);\n"
    "}\n";
static const char *SHADOW_FS =
    "#version 330 core\n"
    "in float depth;\n"
    "void main() {\n"
    "  gl_FragDepth = log2(1.0 + depth * 1.0004) / 24.0;\n"
    "}\n";

int scene_gl_open(GlView *v)
{
    struct SceneGl *s = calloc(1, sizeof *s);
    if (!s) return -1;
    v->scene = s;
    if (gl_link(v, SCENE_VS, SCENE_FS, NULL, 0, &s->prog) != 0) return -1;
    v->gl.UseProgram(s->prog);
    v->gl.Uniform1i(gl_uniform(v, s->prog, "colours"), 0);
    s->u_model = gl_uniform(v, s->prog, "model");
    s->u_haze = gl_uniform(v, s->prog, "haze");
    s->u_hull = gl_uniform(v, s->prog, "hull");
    s->u_height = gl_uniform(v, s->prog, "height");
    s->u_mark = gl_uniform(v, s->prog, "mark");
    s->u_focal = gl_uniform(v, s->prog, "focal");
    s->u_origin = gl_uniform(v, s->prog, "origin");
    s->u_scale = gl_uniform(v, s->prog, "scale");
    s->u_sun = gl_uniform(v, s->prog, "sun");
    s->u_gain = gl_uniform(v, s->prog, "gain");
    s->u_shift = gl_uniform(v, s->prog, "shift");
    s->u_glow_gain = gl_uniform(v, s->prog, "glow_gain");
    s->u_glow_shift = gl_uniform(v, s->prog, "glow_shift");
    s->u_air = gl_uniform(v, s->prog, "air");
    s->u_world = gl_uniform(v, s->prog, "world");
    s->u_place = gl_uniform(v, s->prog, "place");
    s->u_blue = gl_uniform(v, s->prog, "blue");
    s->u_sky_top = gl_uniform(v, s->prog, "sky_top");
    s->u_glow = gl_uniform(v, s->prog, "sunshine");
    s->u_day_sun = gl_uniform(v, s->prog, "day_sun");
    s->u_bias = gl_uniform(v, s->prog, "bias");
    s->u_points = gl_uniform(v, s->prog, "points");
    s->u_through[SCENE_PLAIN] = gl_uniform(v, s->prog, "through");
    s->u_through[SCENE_GLOWING] = gl_uniform(v, s->prog, "through_glow");
    s->u_through[SCENE_SHINING] = gl_uniform(v, s->prog, "through_lamp");
    s->u_glass = gl_uniform(v, s->prog, "glass");
    s->u_glass2 = gl_uniform(v, s->prog, "glass2");
    s->u_shade = gl_uniform(v, s->prog, "shade");
    s->u_specks = gl_uniform(v, s->prog, "specks");
    s->u_spot = gl_uniform(v, s->prog, "spot");
    s->u_spot_height = gl_uniform(v, s->prog, "spot_height");
    if (gl_link(v, SHADOW_VS, SHADOW_FS, NULL, 0, &s->shadow_prog) != 0) return -1;
    s->u_shadow_model = gl_uniform(v, s->shadow_prog, "model");
    s->u_shadow_focal = gl_uniform(v, s->shadow_prog, "focal");
    s->u_shadow_origin = gl_uniform(v, s->shadow_prog, "origin");
    s->u_shadow_scale = gl_uniform(v, s->shadow_prog, "scale");
    v->gl.GenBuffers(1, &s->shadow_vbo);
    v->gl.GenTextures(1, &s->colour_tex);
    v->gl.GenBuffers(1, &s->sky_vbo);
    return gl_ok(v, "scene setup");
}

void scene_gl_close(GlView *v)
{
    struct SceneGl *s = v->scene;
    if (!s) return;
    for (int i = 0; i < SCENE_SLOTS; ++i) {
        if (s->meshes[i].vbo) v->gl.DeleteBuffers(1, &s->meshes[i].vbo);
        shadow_mesh_free(&s->meshes[i].shadow);
    }
    if (s->shadow_vbo) v->gl.DeleteBuffers(1, &s->shadow_vbo);
    if (s->shadow_prog) v->gl.DeleteProgram(s->shadow_prog);
    shadow_volume_free(&s->shadow);
    if (s->sky_vbo) v->gl.DeleteBuffers(1, &s->sky_vbo);
    if (s->prog) v->gl.DeleteProgram(s->prog);
    if (s->colour_tex) v->gl.DeleteTextures(1, &s->colour_tex);
    mesh_free(&s->faces);
    free(s->objects);
    free(s->before);
    free(s);
    v->scene = NULL;
}

static int short_at(const uint32_t *words, unsigned i)
{
    return (int16_t)(words[i / 2] >> (i & 1 ? 16 : 0));
}

static bool bad(const char *what)
{
    SDL_SetError("bad scene: %s", what);
    return false;
}

static SceneVert make_vert(Vec3 p, const uint32_t *normals, unsigned face, unsigned colour,
                           int flags)
{
    return (SceneVert){p.x, p.y, p.z, short_at(normals, 3 * face) / 16384.0f,
                       short_at(normals, 3 * face + 1) / 16384.0f,
                       short_at(normals, 3 * face + 2) / 16384.0f, (float)colour, (float)flags};
}

/* Returns the words of the mesh, or 0 if it is bad. */
static unsigned read_mesh(GlView *v, const uint32_t *words, unsigned left)
{
    struct SceneGl *s = v->scene;
    if (left < SCENE_MESH_WORDS) return bad("short mesh");
    unsigned slot = words[0], vertices = words[1] & 0xffff, faces = words[1] >> 16;
    unsigned indices = words[2];
    int exponent = (int32_t)words[3];
    if (slot >= SCENE_SLOTS || vertices > SCENE_VERTEX_LIMIT || faces > SCENE_FACE_LIMIT ||
        indices > SCENE_INDEX_LIMIT || exponent < -31 || exponent > 31) return bad("mesh head");
    unsigned at = SCENE_MESH_WORDS;
    const uint32_t *points = words + at, *normals = points + (3 * vertices + 1) / 2;
    const uint32_t *records = normals + (3 * faces + 1) / 2, *numbers = records + 2 * faces;
    unsigned total = (unsigned)(numbers - words) + (indices + 1) / 2;
    if (total > left) return bad("cut off mesh");

    SceneMesh *mesh = &s->meshes[slot];
    float unit = ldexpf(1.0f, -exponent), reach = 0;
    Mesh *made = &s->faces;
    made->nverts = made->ntris = 0;
    SceneVert *dots = malloc((indices + 1) * sizeof *dots);
    Vec3 *corners = malloc((indices + 1) * sizeof *corners);
    int ndots = 0;
    unsigned first = 0;
    bool ok = dots && corners;
    for (unsigned f = 0; ok && f < faces; ++f) {
        unsigned flags = records[2 * f] & 0xffff, count = records[2 * f] >> 16;
        unsigned colour = records[2 * f + 1] & 0xffff;
        if (count > indices - first) {
            ok = bad("face");
            break;
        }
        int n = 0, last = -1, start = -1;
        for (unsigned k = 0; ok && k < count; ++k) {
            int i = (uint16_t)short_at(numbers, first + k);
            if ((unsigned)i >= vertices) ok = bad("vertex number");
            /* An outline is closed by its first vertex. */
            if (!ok || i == last || (n && k + 1 == count && i == start)) continue;
            if (!n) start = i;
            last = i;
            Vec3 p = {short_at(points, 3 * i) * unit, short_at(points, 3 * i + 1) * unit,
                      short_at(points, 3 * i + 2) * unit};
            reach = fmaxf(reach, p.x * p.x + p.y * p.y + p.z * p.z);
            corners[n++] = p;
        }
        first += count;
        if (!ok) break;
        if ((flags & 0x60) && !(flags & 8)) {
            /* One dot for each corner. Size 3 depends on the distance. */
            int size = flags & 0x40 ? (flags & 0x20 ? 2 : 1) : 3;
            for (int k = 0; k < n; ++k)
                dots[ndots++] = make_vert(corners[k], normals, f, colour,
                                          VERT_POINT * size |
                                          (flags & SCENE_ON_FACE ? VERT_ON_FACE : 0));
        } else if (n >= 3 && n <= LIVE_CORNERS) {
            /* The colour of a triangle only tells its face. */
            if (mesh_append_face(made, &s->vcap, &s->tcap, corners, n, (Rgb){(float)f, 0, 0}))
                ok = bad("outline");
        }
    }
    SceneVert *data = ok ? malloc((size_t)(3 * made->ntris + ndots + 1) * sizeof *data) : NULL;
    Vec3 *casters = ok ? malloc((size_t)(3 * made->ntris + 1) * sizeof *casters) : NULL;
    int ncasters = 0;
    if (data && casters) {
        for (int t = 0; t < made->ntris; ++t) {
            const Tri *tri = &made->tris[t];
            unsigned f = (unsigned)tri->color.r, flags = records[2 * f] & 0xffff;
            int ours = (flags & 4 ? 0 : VERT_LIT) | (flags & 1 ? VERT_BOTH_SIDES : 0) |
                       (flags & SCENE_ON_FACE ? VERT_ON_FACE : 0);
            const int corner[3] = {tri->i0, tri->i1, tri->i2};
            for (int k = 0; k < 3; ++k)
                data[3 * t + k] = make_vert(made->verts[corner[k]], normals, f,
                                            records[2 * f + 1] & 0xffff, ours);
            /* Fire throws none, and markings none besides that of their face. */
            const unsigned colour = records[2 * f + 1] & 0xffff;
            if ((flags & SCENE_ON_FACE) || (s->colour_words[colour] & SCENE_GLOW)) continue;
            for (int k = 0; k < 3; ++k) casters[ncasters++] = made->verts[corner[k]];
        }
        memcpy(data + 3 * made->ntris, dots, (size_t)ndots * sizeof *dots);
        if (!mesh->vbo) v->gl.GenBuffers(1, &mesh->vbo);
        v->gl.BindBuffer(GL_ARRAY_BUFFER, mesh->vbo);
        v->gl.BufferData(GL_ARRAY_BUFFER, (ptrdiff_t)(3 * made->ntris + ndots) *
                         (ptrdiff_t)sizeof *data, data, GL_STATIC_DRAW);
        mesh->triangle_verts = 3 * made->ntris;
        mesh->points = ndots;
        mesh->radius = sqrtf(reach);
        if (!shadow_mesh_make(&mesh->shadow, casters, ncasters / 3)) ok = bad("out of memory");
    } else if (ok) {
        ok = bad("out of memory");
    }
    free(data);
    free(casters);
    free(dots);
    free(corners);
    return ok ? total : 0;
}

static void read_axes(const uint32_t *words, float axes[9])
{
    for (unsigned i = 0; i < 9; ++i) axes[i] = short_at(words, i) / 16384.0f;
}

static Vec3 cross(Vec3 a, Vec3 b)
{
    return (Vec3){a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

/* The sun is a star with eight points. As in the game, it is empty where its
 * rays cross. Its radius is 1/32 of the distance. */
static int make_sun(const struct SceneGl *s, SceneVert *out, unsigned colour)
{
    static const uint32_t none[2] = {0};
    Vec3 to = {s->sun[0], s->sun[1], s->sun[2]}, across = cross((Vec3){0, 1, 0}, to);
    float size = sqrtf(across.x * across.x + across.y * across.y + across.z * across.z);
    if (size < 1e-3f) across = (Vec3){1, 0, 0}, size = 1;
    across = (Vec3){across.x / size, across.y / size, across.z / size};
    Vec3 up = cross(to, across);
    int n = 0;
    for (int i = 0; i < 8; ++i) {
        /* A point, where its sides meet the next ones, and the middle. */
        const float turn[7] = {0, 0.5f, 0, -0.5f, 0, 1, 0};
        const float far[7] = {1, 0.5412f, 0.4142f, 0.5412f, 0.4142f, 0.4142f, 0};
        static const int corners[9] = {0, 1, 2, 0, 2, 3, 6, 4, 5};
        for (int k = 0; k < 9; ++k) {
            float a = (i + turn[corners[k]]) * 0.785398f, r = far[corners[k]] / 32;
            float x = r * sinf(a), y = r * cosf(a);
            out[n++] = make_vert((Vec3){to.x + across.x * x + up.x * y,
                                        to.y + across.y * x + up.y * y,
                                        to.z + across.z * x + up.z * y},
                                 none, 0, colour, VERT_BOTH_SIDES);
        }
    }
    return n;
}

/* A band around the camera at the distance 1. */
static int make_band(SceneVert *out, float top, float bottom, unsigned colour)
{
    enum { SIDES = 64 };
    static const uint32_t none[2] = {0};
    int n = 0;
    for (int i = 0; i < SIDES; ++i) {
        float a = i * 6.2831853f / SIDES, b = (i + 1) % SIDES * 6.2831853f / SIDES;
        Vec3 corner[4] = {{sinf(a), top, cosf(a)}, {sinf(b), top, cosf(b)},
                          {sinf(b), bottom, cosf(b)}, {sinf(a), bottom, cosf(a)}};
        /* The ends close over the camera and under it. */
        if (top == INFINITY) corner[0] = corner[1] = (Vec3){0, 1, 0};
        if (bottom == -INFINITY) corner[2] = corner[3] = (Vec3){0, -1, 0};
        static const int corners[6] = {0, 1, 2, 0, 2, 3};
        for (int k = 0; k < 6; ++k)
            out[n++] = make_vert(corner[corners[k]], none, 0, colour, VERT_BOTH_SIDES);
    }
    return n;
}

/* As the tint makes it. Leaves TO as it is if there is no such colour. */
static void band_colour(const struct SceneGl *s, const uint32_t *words, unsigned colour, Vec3 *to)
{
    if (colour >= words[SCENE_COLOURS]) return;
    uint32_t rgb = words[SCENE_HEAD + colour];
    int t = rgb & SCENE_GLOW ? 2 : 0;
    *to = (Vec3){(rgb & 255) / 255.0f * s->gain[t].x + s->shift[t].x,
                 (rgb >> 8 & 255) / 255.0f * s->gain[t].y + s->shift[t].y,
                 (rgb >> 16 & 255) / 255.0f * s->gain[t].z + s->shift[t].z};
}

static bool read_sky(GlView *v, const uint32_t *words)
{
    struct SceneGl *s = v->scene;
    static SceneVert made[(SCENE_BAND_LIMIT + 1) * 6 * 64 + 72];
    int sky = words[SCENE_BANDS] & 0xffff, n = 0;
    int ground = (words[SCENE_BANDS] & ~SCENE_IN_CLOUDS) >> 16;
    if (sky + ground > SCENE_BAND_LIMIT) return bad("bands");
    const uint32_t *band = words + SCENE_BAND;
    for (int i = 0; i < sky + ground; ++i) {
        float top = (int16_t)(band[i] >> 16) / (float)SCENE_LEVEL;
        float bottom = i + 1 < sky + ground ? (int16_t)(band[i + 1] >> 16) / (float)SCENE_LEVEL : 0;
        if (i == sky) {
            s->sky_verts = n;
            if (words[SCENE_SUN_COLOUR] != SCENE_NO_SUN)
                n += make_sun(s, made + n, words[SCENE_SUN_COLOUR] & 0xffff);
            s->sun_verts = n - s->sky_verts;
        }
        if (!i) top = INFINITY;
        /* The sky goes on behind the ground. */
        if (i + 1 == sky || i + 1 == sky + ground) bottom = -INFINITY;
        if (top == INFINITY && bottom == -INFINITY) {
            n += make_band(made + n, top, 0, band[i] & 0xffff);
            top = 0;
        }
        n += make_band(made + n, top, bottom, band[i] & 0xffff);
    }
    if (!ground) {
        s->sky_verts = n;
        s->sun_verts = 0;
    }
    s->ground_verts = n - s->sky_verts - s->sun_verts;
    v->gl.BindBuffer(GL_ARRAY_BUFFER, s->sky_vbo);
    v->gl.BufferData(GL_ARRAY_BUFFER, n * (ptrdiff_t)sizeof *made, made, GL_STREAM_DRAW);

    uint32_t haze = words[SCENE_HAZE], light = words[SCENE_LIGHT];
    float day = (light >> 16) / 256.0f;
    s->hill_haze = (light & 0xffff) / 256.0f;
    s->hill_air = (Vec3){(haze & 255) / 255.0f * s->gain[0].x + s->shift[0].x,
                         (haze >> 8 & 255) / 255.0f * s->gain[0].y + s->shift[0].y,
                         (haze >> 16 & 255) / 255.0f * s->gain[0].z + s->shift[0].z};
    /* From the lowest colour of the sky and the highest. */
    s->air = (Vec3){0.86f * day, 1.0f * day, 1.07f * day};
    if (sky) band_colour(s, words, band[sky - 1] & 0xffff, &s->air);
    s->sky_top = s->air;
    if (sky) band_colour(s, words, band[0] & 0xffff, &s->sky_top);
    s->smooth_sky = !(words[SCENE_BANDS] & SCENE_IN_CLOUDS);
    if (s->smooth_sky && sky == 1) {
        /* The game has one colour for twilight and night. */
        s->sky_top = (Vec3){0.84f * s->air.x, 0.86f * s->air.y, 0.90f * s->air.z};
        s->air = (Vec3){1.15f * s->air.x, 1.13f * s->air.y, 1.10f * s->air.z};
    }
    s->blue = !s->smooth_sky ? s->air : (Vec3){0.58f * s->air.x, 0.70f * s->air.y, 0.86f * s->air.z};
    float low = SDL_clamp((0.45f - s->sun[1]) / 0.4f, 0.0f, 1.0f);
    float shine = words[SCENE_SUN_COLOUR] == SCENE_NO_SUN ? 0 : day;
    s->sunshine = (Vec3){shine, (0.92f - 0.30f * low) * shine, (0.75f - 0.50f * low) * shine};
    /* Our own haze goes over that of the game. They are so far away that no more
     * than a trace would be left of them. */
    float ours = 0.70f, clear = (1 - s->hill_haze) * (1 - ours), theirs = s->hill_haze * (1 - ours);
    s->hill_haze = 1 - clear;
    Vec3 far = {(s->blue.x + s->air.x) / 2, (s->blue.y + s->air.y) / 2, (s->blue.z + s->air.z) / 2};
    s->hill_air = (Vec3){(s->hill_air.x * theirs + far.x * ours) / (1 - clear),
                         (s->hill_air.y * theirs + far.y * ours) / (1 - clear),
                         (s->hill_air.z * theirs + far.z * ours) / (1 - clear)};
    return true;
}

/* Parts do not move on what they belong to, nor does the own aircraft around its
 * seat: only rounded places make it look so. */
static void read_rigid(SceneObject *o, const SceneObject *old, const SceneObject *whole)
{
    static const float upright[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    float to[3], place[3], axes[9];
    const float *space = whole ? whole->axes : o->axes;
    if (old) o->rigid = old->rigid;
    for (int k = 0; k < 3; ++k) {
        to[k] = o->place[k];
        if (!whole) continue;
        /* FUN_100446b0 cuts off what is behind the point. */
        to[k] -= whole->place[k];
        to[k] += to[k] > 0 ? 0.5f : to[k] < 0 ? -0.5f : 0;
    }
    for (int k = 0; k < 3; ++k) {
        const float *a = space + 3 * k;
        place[k] = a[0] * to[0] + a[1] * to[1] + a[2] * to[2];
    }
    if (whole) scene_axes_in(space, o->axes, axes);
    else memcpy(axes, upright, sizeof axes);
    scene_rigid_add(&o->rigid, place, axes);
    /* Flaps and wheels do move. */
    o->old_rigid = old && !scene_turned_far(old->rigid.axes, o->rigid.axes, 0.5f) ? old->rigid : o->rigid;
}

static void read_track(const struct SceneGl *s, SceneObject *o, const SceneObject *old)
{
    float seen[3], fix[3];
    if (old) o->track = old->track;
    for (int i = 0; i < 3; ++i) {
        const float *c = s->camera + 3 * i;
        seen[i] = c[0] * o->place[0] + c[1] * o->place[1] + c[2] * o->place[2];
    }
    scene_track_add(&o->track, seen, fix);
    for (int i = 0; i < 3; ++i)
        o->fix[i] = s->camera[i] * fix[0] + s->camera[3 + i] * fix[1] + s->camera[6 + i] * fix[2];
    memcpy(o->old_fix, old ? old->fix : o->fix, sizeof o->fix);
}

/* The camera and what it saw a step before. */
static void read_motion(struct SceneGl *s, const uint32_t *words)
{
    static uint32_t index[2 * SCENE_WORD_LIMIT / SCENE_OBJECT_WORDS];
    const unsigned size = sizeof index / sizeof *index;
    float bend[3];
    const float *step = s->step;
    memcpy(s->old_camera, s->camera, sizeof s->camera);
    read_axes(words + SCENE_CAMERA, s->camera);
    for (int i = 0; i < 3; ++i) {
        int32_t place = (int32_t)words[SCENE_PLACE + i];
        float way = (float)((int64_t)s->place[i] - place);
        bend[i] = way - s->step[i];
        s->step[i] = s->moved[i] = way;
        s->place[i] = place;
    }
    bool inside = s->inside;
    s->inside = false;
    s->seat = -1;
    for (int i = 0; i < s->count; ++i) {
        if (s->objects[i].own == SCENE_OWN) s->seat = i;
        /* One or the other is always there from the seat, and never from outside. */
        s->inside |= s->objects[i].own == SCENE_OWN || s->objects[i].unseen;
    }
    bool jump = inside != s->inside || scene_jumped(bend, s->camera) ||
                scene_turned_far(s->old_camera, s->camera, 0.9f);
    if (jump) {
        memcpy(s->old_camera, s->camera, sizeof s->camera);
        memset(s->moved, 0, sizeof s->moved);
    }

    memset(index, 0, sizeof index);
    for (int i = 0; i < s->count_before; ++i) {
        unsigned at = s->before[i].identity * 2654435761u % size;
        while (index[at]) at = (at + 1) % size;
        index[at] = (uint32_t)i + 1;
    }
    for (int i = 0; i < s->count; ++i) {
        SceneObject *o = &s->objects[i];
        const SceneObject *old = NULL;
        unsigned at = o->identity * 2654435761u % size;
        for (; index[at] && !old; at = (at + 1) % size)
            if (s->before[index[at] - 1].identity == o->identity) old = &s->before[index[at] - 1];
        memcpy(o->old_axes, o->axes, sizeof o->axes);
        memcpy(o->old_place, o->place, sizeof o->place);
        if (old && old->kind != o->kind) old = NULL;
        if (o->kind == SCENE_SOLID) {
            if (o->whole >= 0) read_rigid(o, old && old->whole >= 0 ? old : NULL, &s->objects[o->whole]);
            else if (o->own == SCENE_OWN) read_rigid(o, old && old->own == SCENE_OWN ? old : NULL, NULL);
            else read_track(s, o, jump ? NULL : old);
        }
        if (!old || o->kind == SCENE_HILL || o->kind == SCENE_STARS) continue;
        if (o->kind == SCENE_SHELL || o->kind == SCENE_CANOPY) {
            if (!jump) memcpy(o->old_axes, old->axes, sizeof o->axes);
            continue;
        }
        float far = 0, place[3];
        for (int k = 0; k < 3; ++k) {
            place[k] = old->place[k] + step[k];
            far = fmaxf(far, fabsf(place[k] - o->place[k]));
        }
        /* Faster than any missile. */
        if (far > 3000) continue;
        memcpy(o->old_place, place, sizeof place);
        if (!scene_turned_far(old->axes, o->axes, 0.5f))
            memcpy(o->old_axes, old->axes, sizeof o->axes);
    }
    if (jump && s->seat >= 0)
        memcpy(s->objects[s->seat].old_axes, s->objects[s->seat].axes, sizeof s->objects->axes);
}

static void set_time(struct SceneGl *s, float time)
{
    s->shadow_ready &= time == s->time;
    s->time = time;
    if (time == 1) memcpy(s->eye_camera, s->camera, sizeof s->camera);
    else scene_mix_axes(s->old_camera, s->camera, time, s->eye_camera);
    for (int i = 0; i < 3; ++i) s->eye_moved[i] = (1 - time) * s->moved[i];
}

void scene_gl_time(GlView *v, double now)
{
    set_time(v->scene, scene_clock_at(&v->scene->clock, now));
}

int scene_gl_read(GlView *v, const uint32_t *words, unsigned count)
{
    struct SceneGl *s = v->scene;
    SceneObject *spare = s->before;
    s->before = s->objects;
    s->count_before = s->count;
    s->objects = spare;
    s->count = 0;
    s->shadow_ready = false;
    if (count < SCENE_HEAD || words[SCENE_COLOURS] > SCENE_COLOUR_LIMIT ||
        words[SCENE_MESHES] > SCENE_SLOTS || words[SCENE_OBJECTS] > SCENE_WORD_LIMIT ||
        words[SCENE_COLOURS] > count - SCENE_HEAD) {
        bad("head");
        return -1;
    }
    for (unsigned i = 0; i < 3; ++i) s->sun[i] = short_at(words + SCENE_SUN, i) / 16384.0f;
    /* A10Cuba.exe makes every colour of the screen a little brighter. */
    const float lift = 25 / 255.0f;
    for (int i = 0; i < 4; ++i) {
        uint32_t rgb = words[SCENE_TINT + 2 * i];
        float a = words[SCENE_TINT + 2 * i + 1] / 256.0f;
        s->gain[i] = (Vec3){a, a, a};
        s->shift[i] = (Vec3){(rgb & 255) / 255.0f + lift, (rgb >> 8 & 255) / 255.0f + lift,
                             (rgb >> 16 & 255) / 255.0f + lift};
    }
    s->infrared = fminf((float)words[SCENE_INFRARED] / 256.0f, 1);
    /* Alpha: 255 if the sun lights it, 0 if it glows, a little more if that is a lamp. */
    unsigned char texels[SCENE_COLOUR_LIMIT * 4] = {0};
    unsigned colours = words[SCENE_COLOURS], at = SCENE_HEAD;
    /* Faces with a colour beyond them are black. */
    static uint32_t colour_words[1 << 16];
    memset(colour_words, 0, sizeof colour_words);
    memcpy(colour_words, words + at, colours * sizeof *words);
    s->colour_words = colour_words;
    for (unsigned i = 0; i < colours; ++i, ++at) {
        for (int k = 0; k < 3; ++k) texels[4 * i + k] = (unsigned char)(words[at] >> 8 * k);
        texels[4 * i + 3] = words[at] & SCENE_LIT ? 255 : words[at] & SCENE_LAMP ? 20 :
                             words[at] & SCENE_GLOW ? 0 : 128;
    }
    gl_bind_vao(v);
    v->gl.ActiveTexture(GL_TEXTURE0);
    v->gl.BindTexture(GL_TEXTURE_2D, s->colour_tex);
    v->gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    v->gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    v->gl.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, SCENE_COLOUR_LIMIT, 1, 0, GL_RGBA,
                     GL_UNSIGNED_BYTE, texels);
    if (!read_sky(v, words)) return -1;
    for (unsigned i = 0; i < words[SCENE_MESHES]; ++i) {
        unsigned used = read_mesh(v, words + at, count - at);
        if (!used) return -1;
        at += used;
    }
    unsigned objects = words[SCENE_OBJECTS];
    if (objects > (count - at) / SCENE_OBJECT_WORDS) {
        bad("cut off objects");
        return -1;
    }
    SceneObject *fresh = realloc(s->objects, (objects + 1) * sizeof *fresh);
    if (!fresh) {
        bad("out of memory");
        return -1;
    }
    s->objects = fresh;
    for (unsigned i = 0; i < objects; ++i, at += SCENE_OBJECT_WORDS) {
        SceneObject *o = &s->objects[i];
        o->mesh = words[at] & 0xffff;
        o->kind = words[at] >> 16 & 0xff;
        o->own = words[at] >> 16 & (SCENE_OWN | SCENE_OWN_LOAD);
        o->unseen = words[at] >> 16 & SCENE_UNSEEN;
        o->rigid = o->old_rigid = (struct scene_rigid){0};
        o->track = (struct scene_track){0};
        memset(o->fix, 0, sizeof o->fix);
        memset(o->old_fix, 0, sizeof o->old_fix);
        o->whole = (int)(words[at + 5] >> 16) - 1;
        if (o->mesh >= SCENE_SLOTS || o->kind >= SCENE_KINDS) {
            bad("object");
            return -1;
        }
        read_axes(words + at + 1, o->axes);
        for (unsigned k = 0; k < 3; ++k) o->place[k] = (int32_t)words[at + 6 + k];
        o->identity = words[at + 9];
    }
    s->count = (int)objects;
    for (int i = 0; i < s->count; ++i) {
        SceneObject *o = &s->objects[i];
        if (o->whole >= s->count) {
            bad("part");
            return -1;
        }
        /* One that is not drawn from the seat only throws a shadow. */
        if (o->whole >= 0 && (o->kind != SCENE_SOLID || s->objects[o->whole].kind != SCENE_SOLID ||
                              s->objects[o->whole].whole >= 0 || s->objects[o->whole].unseen))
            o->whole = -1;
    }
    if (!tv_gl_read(v, words)) {
        bad("small screen");
        return -1;
    }
    if (hud_gl_read(v, words, words + at, count - at) < 0) {
        bad("head-up display");
        return -1;
    }
    read_motion(s, words);
    scene_clock_step(&s->clock, SDL_GetTicksNS() / 1e6);
    set_time(s, 1);
    return gl_ok(v, "scene upload");
}

/* The game's cockpit is far too large (four times its A-10). That shows only
 * with two eyes. This puts the dashboard right behind the instruments, which
 * vr.c draws 75 cm ahead. */
static const float SHELL_SIZE = 1 / 3.0f;

/* The axes and the position relative to the camera, at the time that is shown. */
static void object_pose(const struct SceneGl *s, const SceneObject *o, float turned[9], float p[3])
{
    if (s->time == 1) memcpy(turned, o->axes, sizeof o->axes);
    else scene_mix_axes(o->old_axes, o->axes, s->time, turned);
    for (int i = 0; i < 3; ++i) {
        p[i] = o->old_place[i] + s->time * (o->place[i] - o->old_place[i]);
        /* The shell has its own place, stars none, and hills only a height. */
        if (o->kind < SCENE_SHELL || (o->kind == SCENE_HILL && i == 1)) p[i] -= s->eye_moved[i];
    }
    if (o->whole >= 0 || o->own == SCENE_OWN) {
        /* It turns with what it belongs to, or as the camera does. */
        float space[9], in[9], from[3] = {0}, at[3];
        if (o->whole >= 0) object_pose(s, &s->objects[o->whole], space, from);
        else memcpy(space, turned, sizeof space);
        for (int i = 0; i < 3; ++i)
            at[i] = o->old_rigid.place[i] + s->time * (o->rigid.place[i] - o->old_rigid.place[i]);
        scene_mix_axes(o->old_rigid.axes, o->rigid.axes, s->time, in);
        for (int i = 0; i < 3; ++i)
            p[i] = from[i] + space[i] * at[0] + space[3 + i] * at[1] + space[6 + i] * at[2];
        scene_axes_out(space, in, turned);
    } else if (o->kind == SCENE_SOLID) {
        for (int i = 0; i < 3; ++i) p[i] += o->old_fix[i] + s->time * (o->fix[i] - o->old_fix[i]);
    }
    if (o->kind == SCENE_HILL) {
        float far = fmaxf(hypotf(p[0], p[2]), 1), x = p[0] / far, z = p[2] / far;
        memcpy(turned, (float[9]){z, 0, -x, 0, 1, 0, x, 0, z}, sizeof o->axes);
    }
}

/* From the model to the eye, in columns. */
static void model_matrix(const struct SceneGl *s, const SceneObject *o, float m[16])
{
    static const float upright[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    /* These have a camera, no axes. */
    int shell = o->kind == SCENE_SHELL || o->kind == SCENE_CANOPY;
    float turned[9], p[3];
    object_pose(s, o, turned, p);
    const float *c = shell ? turned : s->eye_camera, *axes = shell ? upright : turned;
    memset(m, 0, 16 * sizeof *m);
    for (int row = 0; row < 3; ++row, c += 3) {
        for (int axis = 0; axis < 3; ++axis) {
            const float *a = axes + 3 * axis;
            m[4 * axis + row] = c[0] * a[0] + c[1] * a[1] + c[2] * a[2];
        }
        m[12 + row] = c[0] * p[0] + c[1] * p[1] + c[2] * p[2];
    }
    m[15] = 1;
    if (o->kind == SCENE_SHELL) for (int i = 0; i < 15; ++i) m[i] *= SHELL_SIZE;
    /* So far that both eyes see them alike. */
    if (o->kind == SCENE_STARS) for (int i = 0; i < 15; ++i) m[i] *= 1000;
    if (!s->eye) return;
    for (int column = 0; column < 4; ++column) {
        float *to = m + 4 * column, q[3];
        for (int i = 0; i < 3; ++i) q[i] = to[i] - (column == 3 ? s->eye->offset[i] : 0);
        for (int row = 0; row < 3; ++row) {
            const float *a = s->eye->axes + 3 * row;
            to[row] = a[0] * q[0] + a[1] * q[1] + a[2] * q[2];
        }
    }
}

/* BIAS moves the depth, not the picture: below 1 is nearer. */
static void draw_kinds(GlView *v, unsigned kinds, float bias)
{
    const struct SceneGl *s = v->scene;
    const int stride = (int)sizeof(SceneVert);
    const float *sun = s->sun;
    v->gl.Uniform1f(s->u_bias, bias);
    for (int i = 0; i < s->count; ++i) {
        const SceneObject *o = &s->objects[i];
        const SceneMesh *mesh = &s->meshes[o->mesh];
        if (!(kinds >> o->kind & 1) || !mesh->vbo || o->unseen) continue;
        float m[16];
        model_matrix(s, o, m);
        if (m[14] + mesh->radius <= 0) continue;    /* behind the eye */
        v->gl.UniformMatrix4fv(s->u_model, 1, 0, m);
        v->gl.Uniform1f(s->u_hull, o->own == SCENE_OWN);
        v->gl.Uniform1f(s->u_specks, o->kind == SCENE_TERRAIN || o->kind == SCENE_FLAT);
        /* The sun as the model sees it. The game lights billboards as if
         * they had not turned. */
        float light[3];
        for (int k = 0; k < 3; ++k) {
            const float *a = o->axes + 3 * k;
            light[k] = o->kind == SCENE_BILLBOARD || o->kind >= SCENE_SHELL ? sun[k] :
                       a[0] * sun[0] + a[1] * sun[1] + a[2] * sun[2];
        }
        v->gl.Uniform3f(s->u_sun, light[0], light[1], light[2]);
        v->gl.BindBuffer(GL_ARRAY_BUFFER, mesh->vbo);
        v->gl.VertexAttribPointer(0, 3, GL_FLOAT, 0, stride, (const void *)0);
        v->gl.VertexAttribPointer(1, 3, GL_FLOAT, 0, stride,
                                  (const void *)offsetof(SceneVert, nx));
        v->gl.VertexAttribPointer(2, 2, GL_FLOAT, 0, stride,
                                  (const void *)offsetof(SceneVert, colour));
        if (mesh->triangle_verts) v->gl.DrawArrays(GL_TRIANGLES, 0, mesh->triangle_verts);
        if (mesh->points) v->gl.DrawArrays(GL_POINTS, mesh->triangle_verts, mesh->points);
    }
}

static void draw_sky_part(GlView *v, int first, int count)
{
    const struct SceneGl *s = v->scene;
    const int stride = (int)sizeof(SceneVert);
    SceneObject around = {.kind = SCENE_STARS, .whole = -1, .axes = {1, 0, 0, 0, 1, 0, 0, 0, 1},
                          .old_axes = {1, 0, 0, 0, 1, 0, 0, 0, 1}};
    float m[16];
    model_matrix(s, &around, m);
    for (int i = 0; i < 12; ++i) m[i] *= 1000;
    v->gl.UniformMatrix4fv(s->u_model, 1, 0, m);
    v->gl.BindBuffer(GL_ARRAY_BUFFER, s->sky_vbo);
    v->gl.VertexAttribPointer(0, 3, GL_FLOAT, 0, stride, (const void *)0);
    v->gl.VertexAttribPointer(1, 3, GL_FLOAT, 0, stride, (const void *)offsetof(SceneVert, nx));
    v->gl.VertexAttribPointer(2, 2, GL_FLOAT, 0, stride,
                              (const void *)offsetof(SceneVert, colour));
    if (count) v->gl.DrawArrays(GL_TRIANGLES, first, count);
}

static void draw_ground(GlView *v)
{
    const struct SceneGl *s = v->scene;
    v->gl.Uniform1f(s->u_height, fmaxf(s->place[1] + s->eye_moved[1], 1));
    v->gl.Uniform1f(s->u_specks, 1);
    draw_sky_part(v, s->sky_verts + s->sun_verts, s->ground_verts);
    v->gl.Uniform1f(s->u_specks, 0);
    v->gl.Uniform1f(s->u_height, 0);
}

/* In the order of the game, but the ground covers the feet of the hills. */
static void draw_sky(GlView *v)
{
    const struct SceneGl *s = v->scene;
    v->gl.Disable(GL_DEPTH_TEST);
    v->gl.Uniform1f(s->u_bias, 1);
    v->gl.Uniform1f(s->u_haze, s->smooth_sky ? -2 : 0);
    v->gl.Uniform1f(s->u_specks, 0);
    draw_sky_part(v, 0, s->sky_verts);
    v->gl.Uniform1f(s->u_haze, 0);
    draw_kinds(v, 1u << SCENE_STARS, 1);
    draw_sky_part(v, s->sky_verts, s->sun_verts);
    v->gl.Uniform1f(s->u_haze, s->hill_haze);
    v->gl.Uniform3f(s->u_air, s->hill_air.x, s->hill_air.y, s->hill_air.z);
    draw_kinds(v, 1u << SCENE_HILL, 1);
    v->gl.Uniform1f(s->u_haze, -1);
    v->gl.Uniform3f(s->u_air, s->air.x, s->air.y, s->air.z);
    draw_ground(v);
}

/* The place and the light of the air. */
static void use_air(GlView *v)
{
    const struct SceneGl *s = v->scene;
    static const float same[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    const float *head = s->eye ? s->eye->axes : same;
    float world[16] = {0};
    for (int row = 0; row < 3; ++row) for (int col = 0; col < 3; ++col)
        for (int k = 0; k < 3; ++k) world[4 * row + col] += head[3 * row + k] * s->eye_camera[3 * k + col];
    world[15] = 1;
    v->gl.UniformMatrix4fv(s->u_world, 1, 0, world);
    v->gl.Uniform1f(s->u_place, fmaxf(s->place[1] + s->eye_moved[1], 1));
    /* The specks begin again after 1024 squares. Each eye has its own place. */
    float spot[3], up = 0;
    for (int i = 0; i < 3; ++i) {
        float aside = 0;
        for (int k = 0; s->eye && k < 3; ++k) aside += s->eye_camera[3 * k + i] * s->eye->offset[k];
        int32_t around = s->place[i] % (1024 * 896);
        spot[i] = (float)around + s->eye_moved[i] + aside;
        if (i == 1) up = aside;
    }
    v->gl.Uniform3f(s->u_spot, spot[0], spot[1], spot[2]);
    v->gl.Uniform1f(s->u_spot_height, fmaxf(s->place[1] + s->eye_moved[1] + up, 1));
    v->gl.Uniform3f(s->u_air, s->air.x, s->air.y, s->air.z);
    v->gl.Uniform3f(s->u_blue, s->blue.x, s->blue.y, s->blue.z);
    v->gl.Uniform3f(s->u_sky_top, s->sky_top.x, s->sky_top.y, s->sky_top.z);
    v->gl.Uniform3f(s->u_glow, s->sunshine.x, s->sunshine.y, s->sunshine.z);
    v->gl.Uniform3f(s->u_day_sun, s->sun[0], s->sun[1], s->sun[2]);
}

void scene_gl_glass(const GlView *v, enum scene_light light, float to[16])
{
    const struct SceneGl *s = v->scene;
    static const float grey[3] = {77 / 256.0f, 151 / 256.0f, 28 / 256.0f}, red[3] = {1, 0.41f, 0.172f};
    const int i = light == SCENE_PLAIN ? 0 : 2;
    const float from = fmaxf(s->gain[i].x, 0.01f), gain = s->gain[i + 1].x;
    const float much = s->infrared > 0 && light == SCENE_SHINING ? 0.5f : s->infrared;
    const float before[3] = {s->shift[i].x, s->shift[i].y, s->shift[i].z};
    const float after[3] = {s->shift[i + 1].x, s->shift[i + 1].y, s->shift[i + 1].z};
    memset(to, 0, 16 * sizeof *to);
    for (int row = 0; row < 3; ++row) {
        to[12 + row] = after[row];
        for (int col = 0; col < 3; ++col) {
            float a = gain / from * ((row == col ? 1 - much : 0) + much * red[row] * grey[col]);
            to[4 * col + row] = a;
            to[12 + row] -= a * before[col];
        }
    }
    to[15] = 1;
}

/* What is seen through the glass: nothing without PLANES, else what is inside
 * of all six of them. */
static void use_glass(GlView *v, const float planes[6][3])
{
    const struct SceneGl *s = v->scene;
    float m[16];
    for (int i = 0; i < 3; ++i) {
        scene_gl_glass(v, (enum scene_light)i, m);
        v->gl.UniformMatrix4fv(s->u_through[i], 1, 0, m);
    }
    for (int part = 0; part < 2; ++part) {
        memset(m, 0, sizeof m);
        for (int i = 0; planes && i < 3; ++i) for (int k = 0; k < 3; ++k) m[4 * i + k] = planes[3 * part + i][k];
        v->gl.UniformMatrix4fv(part ? s->u_glass2 : s->u_glass, 1, 0, m);
    }
}

static const float GROUND_BIAS = 1.0006f;

/* The volumes of all shadows. Terrain throws none. */
static void make_shadows(GlView *v)
{
    struct SceneGl *s = v->scene;
    const Vec3 sun = {s->sun[0], s->sun[1], s->sun[2]};
    const float height = (float)s->place[1] + s->eye_moved[1];
    /* No terrain is below 0, but the depth of the ground is a little. */
    const float bottom = -height - 100 - 2 * (GROUND_BIAS - 1) * fmaxf(height, 0);
    /* In a wood all trees turn to the camera. The sun sees them just as wide. */
    const float side = fmaxf(hypotf(sun.x, sun.z), 1e-3f), x = -sun.x / side, z = -sun.z / side;
    const float to_sun[9] = {z, 0, -x, 0, 1, 0, x, 0, z};
    if (s->shadow_ready) return;
    s->shadow_ready = true;
    s->shadow.count = 0;
    for (int i = 0; i < s->count; ++i) {
        const SceneObject *o = &s->objects[i];
        const SceneMesh *mesh = &s->meshes[o->mesh];
        if ((o->kind != SCENE_SOLID && o->kind != SCENE_BILLBOARD) || !mesh->shadow.ntris) continue;
        float axes[9], p[3];
        object_pose(s, o, axes, p);
        /* Not even a dot of the headset or a small screen that is enlarged. */
        if (mesh->radius < 2e-4f * hypotf(hypotf(p[0], p[1]), p[2])) continue;
        if (!shadow_volume_add(&s->shadow, &mesh->shadow, o->kind == SCENE_BILLBOARD ? to_sun : axes, p,
                               sun, 2, bottom)) {
            s->shadow.count = 0;
            break;
        }
    }
    v->gl.BindBuffer(GL_ARRAY_BUFFER, s->shadow_vbo);
    v->gl.BufferData(GL_ARRAY_BUFFER, s->shadow.count * (ptrdiff_t)sizeof *s->shadow.verts,
                     s->shadow.verts, GL_STREAM_DRAW);
}

static void stencil_ops(GlView *v, unsigned front, unsigned back, unsigned passes)
{
    v->gl.StencilOpSeparate(GL_FRONT, GL_KEEP, front, passes);
    v->gl.StencilOpSeparate(GL_BACK, GL_KEEP, back, passes);
}

/* In the stencil: how many volumes a pixel is in, and whether only the ground is there. */
enum { SHADE_BITS = 0x7f, GROUND_BIT = 0x80 };

static void draw_volumes(GlView *v)
{
    const struct SceneGl *s = v->scene;
    SceneObject world = {.kind = SCENE_SOLID, .whole = -1, .axes = {1, 0, 0, 0, 1, 0, 0, 0, 1},
                         .old_axes = {1, 0, 0, 0, 1, 0, 0, 0, 1}};
    float m[16];
    /* Where the camera is at this time. */
    memcpy(world.place, s->eye_moved, sizeof world.place);
    memcpy(world.old_place, s->eye_moved, sizeof world.old_place);
    model_matrix(s, &world, m);
    v->gl.UseProgram(s->shadow_prog);
    v->gl.Uniform3f(s->u_shadow_origin, s->lens[0].x, s->lens[0].y, s->lens[0].z);
    v->gl.Uniform3f(s->u_shadow_focal, s->lens[1].x, s->lens[1].y, s->lens[1].z);
    v->gl.Uniform3f(s->u_shadow_scale, s->lens[2].x, s->lens[2].y, s->lens[2].z);
    v->gl.UniformMatrix4fv(s->u_shadow_model, 1, 0, m);
    v->gl.BindBuffer(GL_ARRAY_BUFFER, s->shadow_vbo);
    v->gl.VertexAttribPointer(0, 3, GL_FLOAT, 0, (int)sizeof(Vec3), (const void *)0);
    v->gl.DisableVertexAttribArray(1);
    v->gl.DisableVertexAttribArray(2);
    v->gl.DrawArrays(GL_TRIANGLES, 0, s->shadow.count);
    v->gl.EnableVertexAttribArray(1);
    v->gl.EnableVertexAttribArray(2);
    v->gl.UseProgram(s->prog);
}

/* Mark in the stencil what is in the shade, if anything throws one. The depth of terrain
 * and solid objects is there already, and no colours are written. What is behind a
 * face counts, so that the eye may be in a shadow, too. */
static bool mark_shade(GlView *v)
{
    const struct SceneGl *s = v->scene;
    if (s->sun[1] < 0.05f) return false;
    make_shadows(v);
    if (!s->shadow.count) return false;
    v->gl.Clear(GL_STENCIL_BUFFER_BIT);
    v->gl.Enable(GL_STENCIL_TEST);
    /* Without terrain only the ground can show a shadow. It has a depth just for this:
     * that of markings that go on for miles is not exact, and they would vanish in it. */
    v->gl.StencilFunc(GL_ALWAYS, GROUND_BIT, 0xff);
    stencil_ops(v, GL_KEEP, GL_KEEP, GL_REPLACE);
    v->gl.Uniform1f(s->u_bias, GROUND_BIAS);
    draw_ground(v);

    v->gl.DepthMask(0);
    v->gl.DepthFunc(GL_LESS);
    v->gl.StencilMask(SHADE_BITS);
    stencil_ops(v, GL_DECR_WRAP, GL_INCR_WRAP, GL_KEEP);
    draw_volumes(v);

    v->gl.DepthMask(1);
    v->gl.DepthFunc(GL_ALWAYS);
    v->gl.StencilFunc(GL_EQUAL, GROUND_BIT, GROUND_BIT);
    stencil_ops(v, GL_KEEP, GL_KEEP, GL_KEEP);
    v->gl.Uniform1f(s->u_bias, 1e10f);      /* as far as the empty buffer */
    draw_ground(v);
    v->gl.StencilMask(0xff);
    v->gl.DepthFunc(GL_LEQUAL);
    v->gl.Disable(GL_STENCIL_TEST);
    return true;
}

/* The colours for what use_view has set up. */
static void draw_scene(GlView *v, float points)
{
    struct SceneGl *s = v->scene;
    v->gl.Uniform3f(s->u_origin, s->lens[0].x, s->lens[0].y, s->lens[0].z);
    v->gl.Uniform3f(s->u_focal, s->lens[1].x, s->lens[1].y, s->lens[1].z);
    v->gl.Uniform3f(s->u_scale, s->lens[2].x, s->lens[2].y, s->lens[2].z);
    v->gl.Uniform1f(s->u_mark, s->eye ? 0 : 0.25f);
    v->gl.Uniform3f(s->u_gain, s->gain[0].x, s->gain[0].y, s->gain[0].z);
    v->gl.Uniform3f(s->u_shift, s->shift[0].x, s->shift[0].y, s->shift[0].z);
    v->gl.Uniform3f(s->u_glow_gain, s->gain[2].x, s->gain[2].y, s->gain[2].z);
    v->gl.Uniform3f(s->u_glow_shift, s->shift[2].x, s->shift[2].y, s->shift[2].z);
    v->gl.Uniform1f(s->u_points, fmaxf(1.0f, points));
    v->gl.ActiveTexture(GL_TEXTURE0);
    v->gl.BindTexture(GL_TEXTURE_2D, s->colour_tex);
    for (unsigned i = 0; i < 6; ++i)
        (i < 3 ? v->gl.EnableVertexAttribArray : v->gl.DisableVertexAttribArray)(i);
    v->gl.Enable(GL_PROGRAM_POINT_SIZE);
    use_air(v);
    draw_sky(v);
    v->gl.Enable(GL_DEPTH_TEST);

    /* First only the depth, a little too far. Then the colours in the order of
     * the lists: of faces in one plane, such as a door in its wall or a line
     * on the runway, the last one stays. */
    const unsigned solids = 1u << SCENE_SOLID | 1u << SCENE_BILLBOARD;
    v->gl.ColorMask(0, 0, 0, 0);
    draw_kinds(v, solids | 1u << SCENE_TERRAIN, 1.0002f);
    const bool shade = v->shadows && mark_shade(v);
    v->gl.DepthMask(0);
    v->gl.ColorMask(1, 1, 1, 1);
    draw_kinds(v, 1u << SCENE_TERRAIN, 1.0f);
    draw_kinds(v, 1u << SCENE_FLAT, 0.9998f);
    if (!v->shadows) draw_kinds(v, 1u << SCENE_SHADOW, 0.9996f);
    draw_kinds(v, solids, 1.0f);
    if (shade) {
        /* The same again, darker. Smoke and trees stay as they are: they turn
         * to the eye, so that the place of a shadow on them is wrong. */
        v->gl.Enable(GL_STENCIL_TEST);
        v->gl.StencilFunc(GL_NOTEQUAL, 0, SHADE_BITS);
        v->gl.Uniform1f(s->u_shade, 1);
        v->gl.Uniform1f(s->u_bias, 1);
        draw_ground(v);
        draw_kinds(v, 1u << SCENE_TERRAIN, 1.0f);
        draw_kinds(v, 1u << SCENE_FLAT, 0.9998f);
        draw_kinds(v, 1u << SCENE_SOLID, 1.0f);
        v->gl.Uniform1f(s->u_shade, 0);
        v->gl.Disable(GL_STENCIL_TEST);
    }
    v->gl.DepthMask(1);
}

/* Over everything else. */
static void draw_shell(GlView *v, int kind)
{
    v->gl.Clear(GL_DEPTH_BUFFER_BIT);
    v->gl.ColorMask(0, 0, 0, 0);
    draw_kinds(v, 1u << kind, 1.0002f);
    v->gl.ColorMask(1, 1, 1, 1);
    draw_kinds(v, 1u << kind, 1.0f);
}

static const SceneObject *find_kind(const struct SceneGl *s, int kind)
{
    const SceneObject *found = NULL;
    for (int i = 0; i < s->count; ++i)
        if (s->objects[i].kind == kind) found = &s->objects[i];
    return found;
}

static void get_seat(const struct SceneGl *s, const SceneObject *shell, float seat[9])
{
    if (s->time == 1) memcpy(seat, shell->axes, 9 * sizeof *seat);
    else scene_mix_axes(shell->old_axes, shell->axes, s->time, seat);
}

/* Infrared behind the glass of our cockpit, which turns like SHELL, or of the
 * flat panel, which does not. Without it the glass is only dark. */
static void use_cockpit_glass(GlView *v, const GlEye *eye, const SceneObject *shell, bool flat)
{
    float planes[6][3], seat[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    bool any = shell && v->scene->infrared > 0;
    if (any && !flat) get_seat(v->scene, shell, seat);
    any = any && cockpit_gl_glass(v, eye, seat, planes);
    use_glass(v, any ? planes : NULL);
}

/* Our cockpit, turned like the game's SHELL. */
static void draw_cockpit(GlView *v, const GlEye *eye, const SceneObject *shell)
{
    const struct SceneGl *s = v->scene;
    float seat[9], sun[3] = {0};
    get_seat(s, shell, seat);
    for (int i = 0; s->sun_verts && i < 3; ++i)
        for (int k = 0; k < 3; ++k) sun[i] += s->eye_camera[3 * i + k] * s->sun[k];
    cockpit_gl_draw(v, eye, seat, (Vec3){sun[0], sun[1], sun[2]}, s->gain[0], s->shift[0],
                    s->infrared <= 0);
}

bool gl_flight_infrared(const GlView *v)
{
    return v->scene && v->scene->infrared > 0;
}

bool scene_gl_has_cockpit(const GlView *v)
{
    return v->window_cockpit && cockpit_gl_ready(v, true) && find_kind(v->scene, SCENE_CANOPY);
}

int scene_gl_draw(GlView *v, int width, int height, const uint32_t *view)
{
    struct SceneGl *s = v->scene;
    const float near_z = (float)(view[2] & 0xffff);
    const float left = -(int16_t)view[0] * 0.25f - 0.5f, top = -(int16_t)(view[0] >> 16) * 0.25f + 0.5f;
    const float fx = (int16_t)view[1] * near_z * 0.25f, fy = (int16_t)(view[1] >> 16) * near_z * 0.25f;
    /* The same view in tangents. */
    const GlEye eye = {.axes = {1, 0, 0, 0, 1, 0, 0, 0, 1}, .left = -left / fx, .right = ((float)width - left) / fx,
                       .up = -top / fy, .down = ((float)height - top) / fy};
    const bool cockpit = scene_gl_has_cockpit(v);
    v->gl.UseProgram(s->prog);
    use_cockpit_glass(v, &eye, cockpit ? find_kind(s, SCENE_CANOPY) : NULL, false);
    /* As in flight_scene. */
    s->lens[0] = (Vec3){left, top, 0};
    /* Things come closer than the game's near plane, such as the runway. */
    s->lens[1] = (Vec3){fx, fy, near_z * 0.25f};
    s->lens[2] = (Vec3){2.0f / (float)width, -2.0f / (float)height, 0};
    draw_scene(v, v->fbo_h / 480.0f);
    if (cockpit) {
        /* The world shakes, the panel stays where the mouse finds it. */
        GlEye still = eye;
        const float x = (float)v->cockpit_shake[0] / fx, y = (float)v->cockpit_shake[1] / fy;
        still.left -= x, still.right -= x, still.up += y, still.down += y;
        draw_cockpit(v, &still, find_kind(s, SCENE_CANOPY));
    }
    else draw_shell(v, SCENE_CANOPY);
    v->gl.Disable(GL_DEPTH_TEST);
    return gl_ok(v, "scene");
}

/* The picture in tangents, from its top left corner. */
static void use_eye(GlView *v, const GlEye *eye)
{
    struct SceneGl *s = v->scene;
    v->gl.UseProgram(s->prog);
    s->lens[0] = (Vec3){-eye->left, eye->up, 0};
    s->lens[1] = (Vec3){1, -1, 0.25f};
    s->lens[2] = (Vec3){2 / (eye->right - eye->left), -2 / (eye->up - eye->down), 0};
    s->eye = eye;
}

float scene_gl_part(const GlView *v)
{
    return v->scene->time;
}

void scene_gl_draw_tv(GlView *v, const GlEye *eye, float points)
{
    static const float all[6][3] = {{0, 0, 1}, {0, 0, 1}, {0, 0, 1}, {0, 0, 1}, {0, 0, 1}, {0, 0, 1}};
    use_eye(v, eye);
    use_glass(v, all);
    draw_scene(v, points);
    v->scene->eye = NULL;
    v->gl.Disable(GL_DEPTH_TEST);
}

int scene_gl_draw_eye(GlView *v, int width, const GlEye *eye)
{
    struct SceneGl *s = v->scene;
    float across = eye->right - eye->left;
    const SceneObject *shell = find_kind(s, SCENE_SHELL);
    const bool cockpit = shell && gl_flight_has_cockpit(v);
    use_eye(v, eye);
    use_cockpit_glass(v, eye, shell, !cockpit);
    /* Dots are as large as in the game's 640 pixels for a right angle. */
    draw_scene(v, width / across / 320);
    if (cockpit) draw_cockpit(v, eye, shell);
    else draw_shell(v, SCENE_SHELL);
    s->eye = NULL;
    v->gl.Disable(GL_DEPTH_TEST);
    return gl_ok(v, "scene for an eye");
}
