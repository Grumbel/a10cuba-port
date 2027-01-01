/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "pe32_hud.h"
#include "pe32_scene.h"

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef int32_t s32;

/* Addresses in A10Sim.dll (docs/renderer-vr.md). */
enum {
    CAMERA_POSE = 0xb1920, CAMERA_POSITION = 0xb1934, DATABASE = 0xb1ab8, SCENARIO = 0xbe5f8,
    PALETTES = 0xbe6b0, MAIN_COLOURS = 0xbe280, TERRAIN_CLASS = 0x9b290, SHADOW_CLASS = 0x99000,
    PILOT_EYE = 0xa4408, JOINT_WHOLE = 4, BLEND_POSES = 0x45de0, GAME_CLOCK = 0xb11cc, HAZE_AT = 0x31110
};
/* The scenario also draws the sky (FUN_10031270). It has the numbers of
 * colours and the objects that it moves along with the camera. */
enum { SKY_COLOUR = 4, SKY_LOW_COLOUR = 6, SKY_LOWEST_COLOUR = 8, SUN_COLOUR = 0xa,
       CLOUD_COLOUR = 0xc, NIGHT_CLOUD_COLOUR = 0xe, NIGHT_COLOUR = 0x10,
       STARS_COUNT = 0x44, HILLS_COUNT = 0x48, SKY_OBJECT = 0x4a, GROUND_OBJECTS = 0x4e,
       STARS = 0x62, HILLS = 0xb6, GROUND_COLOURS = 0x334, GROUND_LEVEL = 0x33c,
       HAZE_COLOUR = 0x352, PLAIN_SKY = 0x358, IN_CLOUDS = 0x35a, NIGHT = 0x35c,
       DAYLIGHT = 0x35e, TWILIGHT = 0x370, INFRARED = 0x374, BRIGHTNESS = 0x27c };
/* The small screen. Of the view, of its aircraft, and of the camera that a
 * selected Maverick has (FUN_1000c540). */
enum { VIEW_PANEL = 0x4c, VIEW_SEAT = 0x17a, VIEW_CORNER = 0x182, SEAT_AIRCRAFT = 0xec, TV_PAGE = 0x4ca, TV_ZOOM = 0x4cb,
       TV_SLEW = 0x4ce, TV_TEST_STEP = 0xc1b88, TV_TOP = 0xa, TV_LEFT = 0xc, TV_BOTTOM = 0xe,
       TV_RIGHT = 0x10, TV_PIXMAP = 0x12, PIXMAP_PIXELS = 0x44, PIXMAP_PITCH = 0x48 };
/* The camera keeps two lists of objects: those with a height, and flat ones
 * on the ground in the order to paint them. */
enum { SOLID_COUNT = 0xd0, SOLID_LIST = 0xd4, FLAT_COUNT = 0xd8, FLAT_LIST = 0xdc };
enum { OBJECT_FLAGS = 0xc, OBJECT_POSE = 0x10, OBJECT_NEAREST = 0x6a, OBJECT_PART_OF = 0x76, OBJECT_LAST_POSE = 0x90,
       OBJECT_TERRAIN_COLOURS = 0x90 };
/* Numbers for the colours of the terrain. Only the table for those in use exists. */
enum { MORE_COLOURS = 0x400, MORE_USED = 0x520 };
/* These face the camera. The latter ones only turn when the game draws them. */
enum { BILLBOARD_CLASS = 0x9a510, MULTI_BILLBOARD_CLASS = 0x9a568, FIRE_CLASS = 0x9aae8,
       TURNING_CLASS = 0x9a478, SCREEN_CLASS = 0x99148 /* parallel to the screen */ };
enum { NOT_DRAWN = 0x10040, BLENDED = 0x80, TURNED = 0x8000000 };       /* object flags */
enum { FACE_BOTH_SIDES = 1, FACE_HIDDEN = 2, FACE_BYTES = 0x14, FILE_FACE_BYTES = 0x12 };

static struct { u32 hash[2], used; } slots[SCENE_SLOTS];
static u32 message[3 + SCENE_WORD_LIMIT], size, frame;
static u32 objects[2048][SCENE_OBJECT_WORDS];
static const u8 *wholes[2048];          /* what each object is a part of, or 0 */
static u32 end, count, meshes, colours;        /* of the message being made */
/* The cockpit's for headset and desktop, if drawn since the last message. */
static const u8 *shells[2];
static u16 shell_axes[2][9];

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
static u32 base_colour(const u8 *image, const u8 *object, const u8 *mesh, u32 face)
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

/* Faces lying on another one, such as windows on a wall, are in a chain at
 * +0x10. The game draws them right after the first one or not at all, from
 * whichever side (FUN_100212f0, FUN_100212b0). Put them into that order and
 * find the first one of each. */
static u16 base_faces[SCENE_FACE_LIMIT], face_order[SCENE_FACE_LIMIT];

static void sort_faces(const u8 *list, u32 faces)
{
    enum { NEXT = 0x10, UNKNOWN = 0xffff, FOLLOWS = 0xfffe };
    u32 count = 0;
    for (u32 i = 0; i < faces; ++i) base_faces[i] = UNKNOWN;
    for (u32 i = 0; i < faces; ++i) {
        u32 next = load16(list + i * FACE_BYTES + NEXT);
        if (next && next < faces && next != i) base_faces[next] = FOLLOWS;
    }
    /* A ring has no first one. The second round finds what is left of it. */
    for (u32 round = 0; round < 2; ++round) {
        for (u32 i = 0; i < faces; ++i) {
            if (base_faces[i] != UNKNOWN && !(round && base_faces[i] == FOLLOWS)) continue;
            u32 next = i;
            do {
                base_faces[next] = (u16)i;
                face_order[count++] = (u16)next;
                next = load16(list + next * FACE_BYTES + NEXT);
            } while (next && next < faces && base_faces[next] == FOLLOWS);
        }
    }
}

static u32 face_flags(const u8 *list, u32 i)
{
    u32 flags = load16(list + i * FACE_BYTES) & ~(FACE_BOTH_SIDES | SCENE_ON_FACE);
    u32 base = base_faces[i];
    return flags | (load16(list + base * FACE_BYTES) & (FACE_BOTH_SIDES | FACE_HIDDEN)) |
           (base != i ? SCENE_ON_FACE : 0);
}

/* Append a mesh at OUT. Returns its size, or 0 if it does not fit. */
static u32 write_mesh(const u8 *image, const u8 *object, const u8 *mesh, u32 *out, u32 room)
{
    u32 vertices = load16(mesh + 0x16), faces = load16(mesh + 0x2a), indices = 0, shown = 0;
    const u8 *points = pointer(mesh + 0x1c), *list = pointer(mesh + 0x2c);
    if (!points || !list || !vertices || vertices > SCENE_VERTEX_LIMIT ||
        !faces || faces > SCENE_FACE_LIMIT) return 0;
    sort_faces(list, faces);
    for (u32 i = 0; i < faces; ++i) {
        const u8 *face = list + i * FACE_BYTES;
        if (face_flags(list, i) & FACE_HIDDEN) continue;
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
    for (u32 k = 0; k < faces; ++k) {
        u32 i = face_order[k];
        const u8 *face = list + i * FACE_BYTES, *normal = points + 6 * (vertices + i);
        const u8 *corner = pointer(face + 8), *base = points + 6 * (vertices + base_faces[i]);
        u32 flags = face_flags(list, i);
        if (flags & FACE_HIDDEN) continue;
        s32 same = 0;
        for (u32 a = 0; a < 6; a += 2) same += (int16_t)load16(normal + a) * (int16_t)load16(base + a);
        if (same < 0) normal = base;
        for (u32 a = 0; a < 3; ++a) *normals++ = load16(normal + 2 * a);
        *records++ = flags | (u32)load16(face + 6) << 16;
        *records++ = base_colour(image, object, mesh, i);
        for (u32 a = 0; a < load16(face + 6); ++a) *numbers++ = load16(corner + 2 * a);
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

/* Make room for an object, after its mesh if the host does not have it. */
static u32 *add_object(const u8 *image, const u8 *object, u32 kind)
{
    const u8 *mesh = object ? pointer(object + OBJECT_NEAREST) : 0;
    int fresh;
    if (!mesh || count == sizeof objects / sizeof *objects) return 0;
    /* Leave room for the objects. */
    u32 *at = message + 3 + end;
    u32 words = write_mesh(image, object, mesh, at, SCENE_WORD_LIMIT - sizeof objects / 4 - end);
    s32 slot = words ? find_slot(at, words, &fresh) : -1;
    if (slot < 0) return 0;
    if (fresh) {
        at[0] = (u32)slot;
        end += words;
        ++meshes;
    }
    wholes[count] = 0;
    u32 *out = objects[count++];
    out[0] = (u32)slot | kind << 16;
    out[9] = (u32)object;
    return out;
}

static void read_pose(u8 *image, const u8 *object, u32 *out)
{
    u32 blended[8];
    const u8 *pose = object + OBJECT_POSE;
    if (load(object + OBJECT_FLAGS) & BLENDED) {
        /* Between two steps of the simulation. */
        ((void (__attribute__((cdecl)) *)(const u8 *, const u8 *, u32 *))(image + BLEND_POSES))(
            object + OBJECT_LAST_POSE, pose, blended);
        pose = (const u8 *)blended;
    }
    static const u16 upright[9] = {0x4000, 0, 0, 0, 0x4000, 0, 0, 0, 0x4000};
    u32 class = load(object) - (u32)image;
    const u8 *axes = pose + 2;
    if (!(load(object + OBJECT_FLAGS) & TURNED)) axes = (const u8 *)upright;
    /* All palms turn to the camera alike, as in FUN_100232a0. */
    else if (class == SCREEN_CLASS) axes = image + CAMERA_POSE + 2;
    else if (class == BILLBOARD_CLASS || class == MULTI_BILLBOARD_CLASS ||
             class == FIRE_CLASS || class == TURNING_CLASS) {
        axes = pointer(image + SCENARIO) + 0x2ae;
        out[0] = (out[0] & 0xffff) | SCENE_BILLBOARD << 16;
    }
    put_shorts(out + 1, axes, 9);
    for (u32 i = 0; i < 3; ++i)
        out[6 + i] = load(pose + 0x14 + 4 * i) - load(image + CAMERA_POSITION + 4 * i);
}

void pe32_scene_shell(const u8 *object, const u8 *axes, int desktop)
{
    shells[desktop] = object;
    for (u32 i = 0; i < 9; ++i) shell_axes[desktop][i] = load16(axes + 2 * i);
}

static u32 height(const u8 *object, u32 corner)
{
    return load16(pointer(pointer(object + OBJECT_NEAREST) + 0x1c) + 6 * corner + 2);
}

/* The bands that the game draws with a wall ahead of the camera, 6000 away
 * (FUN_10030ee0, FUN_10030d20). It has just put its corners in place. */
static void read_bands(const u8 *scenario, u32 *head)
{
    int night = load16(scenario + NIGHT), clouds = load16(scenario + IN_CLOUDS);
    u32 *band = head + SCENE_BAND, sky = 1, ground = 0;
    const u8 *wall = pointer(scenario + SKY_OBJECT);
    u32 colour = night ? clouds ? NIGHT_CLOUD_COLOUR : NIGHT_COLOUR :
                 clouds ? CLOUD_COLOUR : SKY_COLOUR;
    *band++ = load16(scenario + colour) | 0x7fffu << 16;
    if (!night && !clouds && !load16(scenario + TWILIGHT) && !scenario[PLAIN_SKY] && wall) {
        *band++ = load16(scenario + SKY_LOW_COLOUR) | height(wall, 1) << 16;
        *band++ = load16(scenario + SKY_LOWEST_COLOUR) | height(wall, 4) << 16;
        sky = 3;
    }
    /* From above there are up to four. */
    static const u8 corners[4] = {1, 0, 4, 6};
    u32 level = load16(scenario + GROUND_LEVEL);
    wall = level < 4 ? pointer(scenario + GROUND_OBJECTS + 4 * level) : 0;
    for (; wall && ground <= level; ++ground)
        *band++ = load16(scenario + GROUND_COLOURS + 2 * (level - ground)) |
                  height(wall, corners[ground]) << 16;
    head[SCENE_BANDS] = sky | ground << 16 | (clouds ? SCENE_IN_CLOUDS : 0);
    head[SCENE_SUN_COLOUR] = night || clouds ? SCENE_NO_SUN : load16(scenario + SUN_COLOUR);
}

static void read_sky(u8 *image, const u8 *scenario, u32 *head)
{
    const u8 *clock = pointer(image + GAME_CLOCK);
    int night = load16(scenario + NIGHT), clouds = load16(scenario + IN_CLOUDS);
    read_bands(scenario, head);
    head[SCENE_HAZE] = load(scenario + HAZE_COLOUR) & 0xffffff;
    head[SCENE_LIGHT] = (u32)load16(scenario + DAYLIGHT) << 16;
    if (!clock || clouds) return;
    /* The player can switch off both. */
    if (clock[0x73] & 1 && (night || load16(scenario + TWILIGHT))) {
        for (u32 i = 0; i < load16(scenario + STARS_COUNT) && i < 20; ++i) {
            u32 *out = add_object(image, pointer(scenario + STARS + 4 * i), SCENE_STARS);
            if (!out) continue;
            read_pose(image, (const u8 *)out[9], out);
            out[6] = out[7] = out[8] = 0;
        }
    }
    if (!(clock[0x73] & 2)) return;
    for (u32 i = 0; i < load16(scenario + HILLS_COUNT) && i < 25; ++i) {
        const u8 *hill = pointer(scenario + HILLS + 4 * i);
        u32 *out = add_object(image, hill, SCENE_HILL);
        if (!out) continue;
        for (u32 k = 1; k < 6; ++k) out[k] = 0;
        out[6] = load(hill + OBJECT_POSE + 0x14);
        out[7] = load(hill + OBJECT_POSE + 0x18) - load(image + CAMERA_POSITION + 4);
        out[8] = load(hill + OBJECT_POSE + 0x1c);
        /* All are as far away. A square root by Newton. */
        if (head[SCENE_LIGHT] & 0xffff) continue;
        s32 x = (s32)out[6] >> 8, z = (s32)out[8] >> 8, square = x * x + z * z, root = 0x4000;
        if (x > 0x7fff || x < -0x7fff || z > 0x7fff || z < -0x7fff || square <= 0) continue;
        for (u32 k = 0; k < 16; ++k) root = (root + square / root + 1) / 2;
        u32 rest = ((u32 (__attribute__((fastcall)) *)(const u8 *, u32, s32))(image + HAZE_AT))(
            scenario, 0, root << 8) & 0xffff;
        if (rest < 256) head[SCENE_LIGHT] |= 256 - rest;
    }
}

/* As in FUN_10066ec0. */
static u32 read_damage(const u8 *aircraft)
{
    const u8 *gear = pointer(aircraft + 0x2bc);
    const int broken[DAMAGE_KINDS] = {
        [DAMAGE_ENGINE_LEFT] = aircraft[0x2c2] & 7, [DAMAGE_ENGINE_RIGHT] = aircraft[0x2d4] & 7,
        [DAMAGE_SAS] = aircraft[0x180] & 0x40, [DAMAGE_CONTROL] = aircraft[0x180] & 0xf,
        [DAMAGE_FUEL] = aircraft[0x180] & 0x10, [DAMAGE_GUN] = aircraft[0x180] & 0x20,
        [DAMAGE_AIRFRAME] = aircraft[0x182] & 0x1c, [DAMAGE_HUD] = aircraft[0x182] & 0x20,
        [DAMAGE_GEAR] = gear && ((gear[0] | gear[0x46] | gear[0x8c]) & 1)};
    u32 bits = 0;
    for (u32 i = 0; i < DAMAGE_KINDS; ++i) if (broken[i]) bits |= 1u << i;
    return bits;
}

/* The second window of FUN_10039b90. It shows what the camera sees, too. */
static void read_tv(const u8 *image, const u8 *view, const u8 *tv, const u8 *pixmap, u32 *head)
{
    /* Views from outside have no panel and something else in place of the seat. */
    const u8 *seat = pointer(view + VIEW_PANEL) ? pointer(view + VIEW_SEAT) : 0;
    const u8 *aircraft = seat ? pointer(seat + SEAT_AIRCRAFT) : 0;
    for (u32 i = SCENE_TV; i < SCENE_HEAD; ++i) head[i] = 0;
    if (!aircraft || aircraft[TV_PAGE] > SCENE_TV_TEST) return;
    u32 page = aircraft[TV_PAGE], zoom = aircraft[TV_ZOOM];
    head[SCENE_TV] = page;
    head[SCENE_TV_STATE] = page == SCENE_TV_TEST ? load16(image + TV_TEST_STEP) : read_damage(aircraft);
    const u8 *own = tv ? pointer(tv + TV_PIXMAP) : 0;
    u32 pitch = load16(pixmap + PIXMAP_PITCH);
    if (page != SCENE_TV_ON || !own || zoom > 4 || !pitch) return;
    u32 at = load(own + PIXMAP_PIXELS) - load(pixmap + PIXMAP_PIXELS);
    int top = (int16_t)load16(tv + TV_TOP), left = (int16_t)load16(tv + TV_LEFT);
    int height = top - (int16_t)load16(tv + TV_BOTTOM), width = (int16_t)load16(tv + TV_RIGHT) - left;
    if (width <= 0 || height <= 0 || at / pitch > 0x7fff) return;
    head[SCENE_TV] |= SCENE_TV_CAMERA | zoom << 16;
    head[SCENE_TV_LEFT] = (u16)left | (u32)top << 16;
    head[SCENE_TV_SIZE] = (u32)width | (u32)height << 16;
    head[SCENE_TV_FOCAL] = load16(view + 0x3c) | (u32)load16(view + VIEW_CORNER) << 16;
    head[SCENE_TV_PLACE] = (u16)(at % pitch - load16(pixmap + 0xc) / 2) | at / pitch << 16;
    head[SCENE_TV_SLEW] = load(aircraft + TV_SLEW);
}

/* The aircraft that is seen from its cockpit, or 0. */
static const u8 *seat_aircraft(const u8 *view)
{
    const u8 *seat = pointer(view + VIEW_PANEL) ? pointer(view + VIEW_SEAT) : 0;
    return seat ? pointer(seat + SEAT_AIRCRAFT) : 0;
}

/* The same if the camera is at the pilot's eye (FUN_1000e8c0). */
static const u8 *from_seat(const u8 *image, const u8 *view)
{
    const u8 *aircraft = seat_aircraft(view), *pose = aircraft + OBJECT_POSE;
    if (!aircraft) return 0;
    for (u32 i = 0; i < 3; ++i) {
        s32 sum = 0x2000;
        for (u32 axis = 0; axis < 3; ++axis)
            sum += (int16_t)load16(pose + 2 + 6 * axis + 2 * i) * (int16_t)load16(image + PILOT_EYE + 2 * axis);
        s32 off = (s32)(load(pose + 0x14 + 4 * i) + (u32)(sum >> 14) - load(image + CAMERA_POSITION + 4 * i));
        if (off > 1 || off < -1) return 0;
    }
    return aircraft;
}

/* Parts come one after the other, so that the last whole is often the next one. */
static void number_wholes(void)
{
    u32 at = 0;
    for (u32 i = 0; i < count; ++i) {
        if (!wholes[i]) continue;
        u32 tried = 0;
        for (; tried < count && objects[at][9] != (u32)wholes[i]; ++tried) at = (at + 1) % count;
        /* All that is in the world is also a part of the land. */
        if (tried < count && at != i && (objects[at][0] >> 16 & 0xff) == SCENE_SOLID) objects[i][5] |= (at + 1) << 16;
    }
}

void pe32_scene_read(u8 *image, const u8 *view, const u8 *tv, const u8 *camera, const u8 *pixmap)
{
    const u8 *database = pointer(image + DATABASE), *scenario = pointer(image + SCENARIO);
    /* The host never got the meshes of an unsent message. */
    if (size) pe32_scene_reset();
    size = 0;
    const u8 *cockpits[2] = {shells[0], shells[1]};
    shells[0] = shells[1] = 0;
    if (!database || !scenario || load16(pixmap + 0x58) > 4) return;
    const u8 *palette = pointer(image + PALETTES + 4 * load16(pixmap + 0x58));
    if (!palette || !pointer(palette + 0x5c) || !pointer(palette + 0x60)) return;
    ++frame;
    /* As in FUN_1007ac60: the colours of the database and then those of the
     * terrain. Higher numbers are shades that the game has made. */
    const u8 *more = pointer(database + 0x524);
    u32 *head = message + 3, own = load(database + 0x410);
    end = SCENE_HEAD;
    count = meshes = 0;
    colours = own + (more ? MORE_COLOURS : 0);
    if (own > SCENE_COLOUR_LIMIT - MORE_COLOURS) return;
    put_shorts(head + SCENE_CAMERA, image + CAMERA_POSE + 2, 9);
    put_shorts(head + SCENE_SUN, scenario + 0x222, 3);
    for (u32 i = 0; i < 3; ++i) head[SCENE_PLACE + i] = load(image + CAMERA_POSITION + 4 * i);
    const u8 *colour = pointer(database + 0x414);
    u32 used = own + (more ? load16(database + MORE_USED) : 0);
    for (u32 i = 0; i < 4; ++i) {
        /* One table for ordinary colours, one for glowing ones. */
        const u8 *tint = pointer(palette + 0x5c + (i & 2) * 2) + 6 * (i & 1);
        head[SCENE_TINT + 2 * i] = load(tint) & 0xffffff;
        head[SCENE_TINT + 2 * i + 1] = load16(tint + 4);
    }
    for (u32 i = 0; i < colours; ++i, colour += 6) {
        if (i == own) colour = more;
        if (i >= used) {
            head[end++] = 0;
            continue;
        }
        /* As in FUN_10020ec0. */
        int lit = !(colour[3] & 1) && load16(colour + 4) == load16(image + MAIN_COLOURS);
        head[end++] = (load(colour) & 0xffffff) | (lit ? SCENE_LIT : 0) |
                     (colour[3] & 1 ? SCENE_GLOW : 0) | ((colour[3] & 3) == 1 ? SCENE_LAMP : 0);
    }
    read_sky(image, scenario, head);
    const u8 *own_aircraft = from_seat(image, view), *seat = seat_aircraft(view);
    int seen = 0;
    for (u32 flat = 0; flat < 2; ++flat) {
        u32 left = load16(camera + (flat ? FLAT_COUNT : SOLID_COUNT));
        const u8 *list = pointer(camera + (flat ? FLAT_LIST : SOLID_LIST));
        for (; list && left; --left, list += 4) {
            const u8 *object = pointer(list);
            if (!object || load(object + OBJECT_FLAGS) & NOT_DRAWN) continue;
            /* Out of its range. Attached parts depend on the whole instead. */
            const u8 *joint = pointer(object + OBJECT_PART_OF);
            if (!joint &&
                (s32)load(object + 0x34) > (s32)load(object + 0x38)) continue;
            u32 class = load(object) - (u32)image;
            u32 *out = add_object(image, object,
                                  class == SHADOW_CLASS ? SCENE_SHADOW : flat ? SCENE_FLAT :
                                  class == TERRAIN_CLASS ? SCENE_TERRAIN : SCENE_SOLID);
            if (!out) continue;
            read_pose(image, object, out);
            seen |= object == seat;
            if (!flat && joint) wholes[count - 1] = pointer(joint + JOINT_WHOLE);
            if (flat || !own_aircraft) continue;
            if (object == own_aircraft) out[0] |= SCENE_OWN << 16;
            else if (joint && pointer(joint + JOINT_WHOLE) == own_aircraft) out[0] |= SCENE_OWN_LOAD << 16;
        }
    }
    if (seat && !seen) {
        u32 *out = add_object(image, seat, SCENE_SOLID | SCENE_UNSEEN);
        if (out) read_pose(image, seat, out);
    }
    for (u32 k = 0; k < 2; ++k) {
        u32 *out = cockpits[k] ? add_object(image, cockpits[k], k ? SCENE_CANOPY : SCENE_SHELL) : 0;
        if (!out) continue;
        put_shorts(out + 1, (const u8 *)shell_axes[k], 9);
        for (u32 i = 0; i < 3; ++i) out[6 + i] = load(cockpits[k] + OBJECT_POSE + 0x14 + 4 * i);
    }
    number_wholes();
    for (u32 i = 0; i < count; ++i)
        for (u32 k = 0; k < SCENE_OBJECT_WORDS; ++k) head[end++] = objects[i][k];
    end += pe32_hud_write(head, head + end, SCENE_WORD_LIMIT - end, view, pixmap);
    /* The darker it is the less of the colours is left (FUN_10031cb0). */
    head[SCENE_INFRARED] = load16(scenario + INFRARED) ? 320u - load16(scenario + BRIGHTNESS) : 0;
    read_tv(image, view, tv, pixmap, head);
    head[SCENE_COLOURS] = colours;
    head[SCENE_MESHES] = meshes;
    head[SCENE_OBJECTS] = count;
    message[0] = SCENE_FRAME;
    message[1] = end;
    message[2] = count;
    size = 3 + end;
}

int pe32_scene_has_hud(void)
{
    return size && message[3 + SCENE_MARKS];
}

const u32 *pe32_scene_message(u32 *words)
{
    *words = size;
    size = 0;
    return *words ? message : 0;
}
