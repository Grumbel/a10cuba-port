/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "pe32_scene.h"

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef int32_t s32;

/* Addresses in A10Sim.dll (docs/renderer-vr.md). */
enum {
    CAMERA_POSE = 0xb1920, CAMERA_POSITION = 0xb1934, DATABASE = 0xb1ab8, SCENARIO = 0xbe5f8,
    PALETTES = 0xbe6b0, MAIN_COLOURS = 0xbe280, TERRAIN_CLASS = 0x9b290, SHADOW_CLASS = 0x99000,
    BLEND_POSES = 0x45de0
};
/* The camera keeps two lists of objects: those with a height, and flat ones
 * on the ground in the order to paint them. */
enum { SOLID_COUNT = 0xd0, SOLID_LIST = 0xd4, FLAT_COUNT = 0xd8, FLAT_LIST = 0xdc };
enum { OBJECT_FLAGS = 0xc, OBJECT_POSE = 0x10, OBJECT_NEAREST = 0x6a, OBJECT_LAST_POSE = 0x90,
       OBJECT_TERRAIN_COLOURS = 0x90 };
enum { MORE_COLOURS = 0x400 };
/* These face the camera. The latter ones only turn when the game draws them. */
enum { BILLBOARD_CLASS = 0x9a510, MULTI_BILLBOARD_CLASS = 0x9a568, FIRE_CLASS = 0x9aae8,
       TURNING_CLASS = 0x9a478, SCREEN_CLASS = 0x99148 /* parallel to the screen */ };
enum { NOT_DRAWN = 0x10040, BLENDED = 0x80, TURNED = 0x8000000 };       /* object flags */
enum { FACE_HIDDEN = 2, FACE_BYTES = 0x14, FILE_FACE_BYTES = 0x12 };

static struct { u32 hash[2], used; } slots[SCENE_SLOTS];
static u32 message[3 + SCENE_WORD_LIMIT], size, frame;
static u32 objects[2048][SCENE_OBJECT_WORDS];
static const u8 *shell;        /* the cockpit's, if drawn since the last message */
static u16 shell_axes[9];

static u32 load(const u8 *at)
{
    return *(const u32 __attribute__((aligned(1), may_alias)) *)at;
}

static u16 load16(const u8 *at)
{
    return *(const u16 __attribute__((aligned(1), may_alias)) *)at;
}

static const u8 *pointer(const u8 *at)
{
    return (const u8 *)load(at);
}

static void put_shorts(u32 *out, const u8 *in, u32 count)
{
    for (u32 i = 0; i + 1 < count; i += 2) *out++ = load(in + 2 * i);
    if (count & 1) *out = load16(in + 2 * (count - 1));
}

void pe32_scene_reset(void)
{
    for (u32 i = 0; i < SCENE_SLOTS; ++i) slots[i].used = slots[i].hash[0] = slots[i].hash[1] = 0;
    frame = size = 0;
}

/* The colour in the database. The game replaces the one it draws with by a
 * colour that includes light and haze, past the ones of the database. */
static u32 base_colour(const u8 *image, const u8 *object, const u8 *mesh, u32 face, u32 colours)
{
    u32 colour = load16(pointer(mesh + 0x2c) + face * FACE_BYTES + 4);
    if (colour < colours) return colour;
    if (load(object) == (u32)image + TERRAIN_CLASS) {
        /* Terrain is made at run time. */
        const u8 *list = pointer(object + OBJECT_TERRAIN_COLOURS);
        return list ? load16(list + 2 * face) : 0;
    }
    const u8 *file = pointer(mesh + 4) ? pointer(pointer(mesh + 4) + 0x18) : 0;
    return file ? load16(file + face * FILE_FACE_BYTES + 2) : 0;
}

/* Append a mesh at OUT. Returns its size, or 0 if it does not fit. */
static u32 write_mesh(const u8 *image, const u8 *object, const u8 *mesh, u32 colours,
                      u32 *out, u32 room)
{
    u32 vertices = load16(mesh + 0x16), faces = load16(mesh + 0x2a), indices = 0, shown = 0;
    const u8 *points = pointer(mesh + 0x1c), *list = pointer(mesh + 0x2c);
    if (!points || !list || !vertices || vertices > SCENE_VERTEX_LIMIT ||
        !faces || faces > SCENE_FACE_LIMIT) return 0;
    for (u32 i = 0; i < faces; ++i) {
        const u8 *face = list + i * FACE_BYTES;
        if (load16(face) & FACE_HIDDEN) continue;
        indices += load16(face + 6);
        ++shown;
    }
    u32 at = SCENE_MESH_WORDS, vertex_words = (3 * vertices + 1) / 2;
    u32 total = at + vertex_words + (3 * shown + 1) / 2 + 2 * shown + (indices + 1) / 2;
    if (!shown || indices > SCENE_INDEX_LIMIT || total > room) return 0;
    out[1] = vertices | shown << 16;
    out[2] = indices;
    out[3] = (u32)(s32)(int16_t)load16(mesh + 0x20);
    put_shorts(out + at, points, 3 * vertices);
    at += vertex_words;
    u16 __attribute__((may_alias)) *normals = (void *)(out + at);
    u32 *records = out + at + (3 * shown + 1) / 2;
    u16 __attribute__((may_alias)) *numbers = (void *)(records + 2 * shown);
    normals[3 * shown] = 0;     /* the padding; else a record or a number */
    if (indices & 1) numbers[indices] = 0;
    for (u32 i = 0; i < faces; ++i) {
        const u8 *face = list + i * FACE_BYTES, *normal = points + 6 * (vertices + i);
        const u8 *corner = pointer(face + 8);
        if (load16(face) & FACE_HIDDEN) continue;
        for (u32 k = 0; k < 3; ++k) *normals++ = load16(normal + 2 * k);
        *records++ = load16(face) | (u32)load16(face + 6) << 16;
        *records++ = base_colour(image, object, mesh, i, colours);
        for (u32 k = 0; k < load16(face + 6); ++k) *numbers++ = load16(corner + 2 * k);
    }
    return total;
}

/* The slot with the mesh in OUT, or an unused one with FRESH set. */
static s32 find_slot(const u32 *out, u32 words, int *fresh)
{
    u32 a = 2166136261u, b = 0x9e3779b9u, oldest = 0;
    for (u32 i = 1; i < words; ++i) {
        a = (a ^ out[i]) * 16777619u;
        a ^= a >> 15;
        b = (b + out[i]) * 0x85ebca6bu;
        b ^= b >> 13;
    }
    /* Look only at a few places, so that a mesh is found without a search. */
    u32 first = a % SCENE_SLOTS;
    for (u32 i = 0; i < 16; ++i) {
        u32 slot = (first + i) % SCENE_SLOTS;
        if (slots[slot].used && slots[slot].hash[0] == a && slots[slot].hash[1] == b) {
            slots[slot].used = frame;
            *fresh = 0;
            return (s32)slot;
        }
        if (!i || slots[slot].used < slots[oldest].used) oldest = slot;
    }
    if (slots[oldest].used == frame) return -1;
    slots[oldest].hash[0] = a;
    slots[oldest].hash[1] = b;
    slots[oldest].used = frame;
    *fresh = 1;
    return (s32)oldest;
}

static void read_pose(u8 *image, const u8 *object, u32 kind, s32 slot, u32 *out)
{
    u32 blended[8];
    const u8 *pose = object + OBJECT_POSE;
    if (load(object + OBJECT_FLAGS) & BLENDED) {
        /* Between two steps of the simulation. */
        ((void (__attribute__((cdecl)) *)(const u8 *, const u8 *, u32 *))(image + BLEND_POSES))(
            object + OBJECT_LAST_POSE, pose, blended);
        pose = (const u8 *)blended;
    }
    out[0] = (u32)slot | kind << 16;
    static const u16 upright[9] = {0x4000, 0, 0, 0, 0x4000, 0, 0, 0, 0x4000};
    u32 class = load(object) - (u32)image;
    const u8 *axes = pose + 2;
    if (!(load(object + OBJECT_FLAGS) & TURNED)) axes = (const u8 *)upright;
    /* All palms turn to the camera alike, as in FUN_100232a0. */
    else if (class == SCREEN_CLASS) axes = image + CAMERA_POSE + 2;
    else if (class == BILLBOARD_CLASS || class == MULTI_BILLBOARD_CLASS ||
             class == FIRE_CLASS || class == TURNING_CLASS) {
        axes = pointer(image + SCENARIO) + 0x2ae;
        out[0] = (u32)slot | SCENE_BILLBOARD << 16;
    }
    put_shorts(out + 1, axes, 9);
    for (u32 i = 0; i < 3; ++i)
        out[6 + i] = load(pose + 0x14 + 4 * i) - load(image + CAMERA_POSITION + 4 * i);
}

void pe32_scene_shell(const u8 *object, const u8 *axes)
{
    shell = object;
    for (u32 i = 0; i < 9; ++i) shell_axes[i] = load16(axes + 2 * i);
}

void pe32_scene_read(u8 *image, const u8 *camera, const u8 *pixmap)
{
    const u8 *database = pointer(image + DATABASE), *scenario = pointer(image + SCENARIO);
    /* The host never got the meshes of an unsent message. */
    if (size) pe32_scene_reset();
    size = 0;
    const u8 *cockpit = shell;
    shell = 0;
    if (!database || !scenario || load16(pixmap + 0x58) > 4) return;
    const u8 *palette = pointer(image + PALETTES + 4 * load16(pixmap + 0x58));
    if (!palette || !pointer(palette + 0x5c) || !pointer(palette + 0x60)) return;
    ++frame;
    /* As in FUN_1007ac60: the colours of the database and then those of the
     * terrain. Higher numbers are shades that the game has made. */
    const u8 *more = pointer(database + 0x524);
    u32 *head = message + 3, own = load(database + 0x410), at = SCENE_HEAD;
    u32 colours = own + (more ? MORE_COLOURS : 0);
    if (own > SCENE_COLOUR_LIMIT - MORE_COLOURS) return;
    put_shorts(head + SCENE_CAMERA, image + CAMERA_POSE + 2, 9);
    put_shorts(head + SCENE_SUN, scenario + 0x222, 3);
    for (u32 i = 0; i < 3; ++i) head[SCENE_PLACE + i] = load(image + CAMERA_POSITION + 4 * i);
    const u8 *colour = pointer(database + 0x414);
    for (u32 i = 0; i < 4; ++i) {
        /* One table for ordinary colours, one for glowing ones. */
        const u8 *tint = pointer(palette + 0x5c + (i & 2) * 2) + 6 * (i & 1);
        head[SCENE_TINT + 2 * i] = load(tint) & 0xffffff;
        head[SCENE_TINT + 2 * i + 1] = load16(tint + 4);
    }
    for (u32 i = 0; i < colours; ++i, colour += 6) {
        if (i == own) colour = more;
        /* As in FUN_10020ec0. */
        int lit = !(colour[3] & 1) && load16(colour + 4) == load16(image + MAIN_COLOURS);
        head[at++] = (load(colour) & 0xffffff) | (lit ? SCENE_LIT : 0) |
                     (colour[3] & 1 ? SCENE_GLOW : 0);
    }
    u32 count = 0, meshes = 0;
    for (u32 flat = 0; flat < 2; ++flat) {
        u32 left = load16(camera + (flat ? FLAT_COUNT : SOLID_COUNT));
        const u8 *list = pointer(camera + (flat ? FLAT_LIST : SOLID_LIST));
        for (; list && left && count < sizeof objects / sizeof *objects; --left, list += 4) {
            const u8 *object = pointer(list), *mesh = object ? pointer(object + OBJECT_NEAREST) : 0;
            int fresh;
            if (!mesh || load(object + OBJECT_FLAGS) & NOT_DRAWN) continue;
            /* Out of its range. Attached parts depend on the whole instead. */
            if (!load(object + 0x76) &&
                (s32)load(object + 0x34) > (s32)load(object + 0x38)) continue;
            /* Leave room for the objects. */
            u32 room = SCENE_WORD_LIMIT - sizeof objects / 4 - at;
            u32 words = write_mesh(image, object, mesh, colours, head + at, room);
            s32 slot = words ? find_slot(head + at, words, &fresh) : -1;
            if (slot < 0) continue;
            if (fresh) {
                head[at] = (u32)slot;
                at += words;
                ++meshes;
            }
            u32 class = load(object) - (u32)image;
            u32 kind = class == SHADOW_CLASS ? SCENE_SHADOW : flat ? SCENE_FLAT :
                       class == TERRAIN_CLASS ? SCENE_TERRAIN : SCENE_SOLID;
            objects[count][9] = (u32)object;
            read_pose(image, object, kind, slot, objects[count++]);
        }
    }
    const u8 *mesh = cockpit ? pointer(cockpit + OBJECT_NEAREST) : 0;
    if (mesh && count < sizeof objects / sizeof *objects) {
        int fresh;
        u32 words = write_mesh(image, cockpit, mesh, colours, head + at,
                               SCENE_WORD_LIMIT - sizeof objects / 4 - at);
        s32 slot = words ? find_slot(head + at, words, &fresh) : -1;
        if (slot >= 0) {
            if (fresh) {
                head[at] = (u32)slot;
                at += words;
                ++meshes;
            }
            u32 *out = objects[count++];
            out[0] = (u32)slot | SCENE_SHELL << 16;
            out[9] = (u32)cockpit;
            put_shorts(out + 1, (const u8 *)shell_axes, 9);
            for (u32 i = 0; i < 3; ++i)
                out[6 + i] = load(cockpit + OBJECT_POSE + 0x14 + 4 * i);
        }
    }
    for (u32 i = 0; i < count; ++i)
        for (u32 k = 0; k < SCENE_OBJECT_WORDS; ++k) head[at++] = objects[i][k];
    head[SCENE_COLOURS] = colours;
    head[SCENE_MESHES] = meshes;
    head[SCENE_OBJECTS] = count;
    message[0] = SCENE_FRAME;
    message[1] = at;
    message[2] = count;
    size = 3 + at;
}

const u32 *pe32_scene_message(u32 *words)
{
    *words = size;
    size = 0;
    return *words ? message : 0;
}
