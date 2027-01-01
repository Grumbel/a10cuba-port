/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef A10_SCENE_FRAME_H
#define A10_SCENE_FRAME_H

/* What there is in the world, for a host that draws it by itself. With
 * OPTION_POLYGONS 2 the runner sends {SCENE_FRAME, words, objects} and that
 * many 32-bit words before each frame: the head, the colours, the new meshes
 * the objects, and the marks of the head-up display. Shorts are packed in pairs, the first one low.
 *
 * Objects outside of the view are included, and always with their most
 * detailed mesh. Only billboards are turned for the present camera.
 *
 * Mesh: {slot, vertices | faces << 16, indices, exponent}, x,y,z shorts for
 * each vertex, the same for the normal (Q14) of each face, {flags | indices
 * << 16, colour} for each face, and the vertex numbers of all faces as shorts.
 * Each group is padded to whole words. Multiply vertices by 2^-exponent. The
 * mesh replaces the one that was in the slot. Faces have the flags of the
 * database (docs/mission-format.md); hidden ones are left out. Those with
 * SCENE_ON_FACE lie on the last face without it.
 *
 * Object: {slot | kind << 16, 10 shorts, x, y, z, identity}. The last short is
 * 1 + the number of the solid object that this one is a part of, or 0. The
 * identity is the same in the next message, never 0. The first 9 shorts are
 * the local axes X, Y, Z in the world (Q14), the position is relative to the
 * camera. Flat and shadow objects are in the order to paint them.
 * The canopy is upright and has a camera of its own at zero, whose rows are in
 * place of the axes. While a headset asks for frames there is also a shell for
 * it, whose rows lead to the seat's space (vr_protocol.h).
 *
 * In a view from the seat the own aircraft has SCENE_OWN with its kind, and what
 * hangs on it SCENE_OWN_LOAD. All positions are rounded, but those do not move in the
 * seat's space, so that a host can find out better ones.
 *
 * From the seat the game mostly hides the own aircraft. It is still in the message, with
 * SCENE_UNSEEN: not to be drawn, but it throws a shadow.
 *
 * Hills on the horizon and stars go along with the camera, hills only
 * sideways. Hills have no axes: they face the camera.
 *
 * Sky and ground are bands around the camera. Each begins at a height, the
 * tangent of the angle above the horizon times SCENE_LEVEL, and goes down to
 * the next one. The first one of the sky begins straight above, the last one
 * of the ground ends straight below.
 *
 * Mark: {kind | SCENE_MARK_MOVES, x | y << 16, ...}, from the top left corner of
 * the display in the game's pixels. Lines have both ends in 16ths of a pixel.
 * Glyphs have {bytes | rows << 16} and the bits, padded to whole words, the
 * highest one of each byte at the left. Bits 8 and 12 of their size begin what
 * to add to x and y, in 16ths of a pixel. Marks that move have the part of the
 * display they belong to << 16, the same in the next message.
 *
 * SCENE_MARK_LADDER is not drawn: {kind | scale << 16, x | y << 16, pitch | roll
 * << 16}. Marks with SCENE_MARK_ON_LADDER are where they are for these angles
 * (0x10000 is all round), which turn them around x, y and move them down by
 * pitch * scale / 0x10000 pixels before that. The game rounds this way down: bits
 * 8 to 15 of the first word are what is missing, in 256ths of a pixel. */
#define SCENE_FRAME 0xa10f000eu

enum {
    SCENE_CAMERA,                   /* rows of the matrix from world to eye, like an object's axes */
    SCENE_SUN = SCENE_CAMERA + 5,   /* direction to the sun, 3 shorts (Q14) */
    SCENE_PLACE = SCENE_SUN + 2,    /* of the camera in the world: x, y, z */
    SCENE_COLOURS = SCENE_PLACE + 3,    /* how many of each */
    SCENE_MESHES,
    SCENE_OBJECTS,
    /* {r | g << 8 | b << 16, a}: a colour becomes c * a / 256 + rgb with the
     * present light, in the open and behind the HUD's glass. */
    SCENE_TINT,
    SCENE_GLASS = SCENE_TINT + 2,
    /* The same two for colours that glow, which night does not darken. */
    SCENE_GLOW_TINT = SCENE_GLASS + 2,
    SCENE_GLOW_GLASS = SCENE_GLOW_TINT + 2,
    SCENE_BANDS = SCENE_GLOW_GLASS + 2,     /* sky | ground << 16: how many of each, and SCENE_IN_CLOUDS */
    SCENE_BAND,                     /* colour | height << 16, SCENE_BAND_LIMIT times */
    SCENE_SUN_COLOUR = SCENE_BAND + 8,      /* or SCENE_NO_SUN */
    SCENE_HAZE,                     /* of the game, r | g << 8 | b << 16 */
    /* How much of it the hills have | daylight << 16, 256 is all. */
    SCENE_LIGHT,
    SCENE_MARKS,                    /* how many, 0 without a display */
    SCENE_HUD_PLACE,                /* x from the middle of the picture | y << 16 */
    SCENE_HUD_SIZE,
    SCENE_HUD_VIEW,                 /* focal | top << 16, both in pixels */
    SCENE_HUD_INK,                  /* in the frame's palette */
    /* Infrared is the tint of the glass and of the TV after another step:
     * c becomes c + (grey(c) * (1, 0.41, 0.17) - c) * this / 256. Those that
     * lamps have go half of the way. 0 without it. */
    SCENE_INFRARED,
    SCENE_TV,                       /* enum scene_tv | SCENE_TV_CAMERA | how often it doubles << 16 */
    /* With SCENE_TV_CAMERA: a second window to what the camera sees, in pixels
     * from the point straight ahead at the focal length doubled that often. */
    SCENE_TV_LEFT,                  /* left | top << 16 (up is positive) */
    SCENE_TV_SIZE,                  /* width | height << 16 */
    SCENE_TV_FOCAL,                 /* focal | what is cut off the corners << 16 */
    SCENE_TV_PLACE,                 /* left from the middle of the picture | top << 16 */
    SCENE_TV_SLEW,                  /* right | up << 16, 4096 for the whole way */
    SCENE_TV_STATE,                 /* on the test page its step, else a bit for each damage */
    SCENE_HEAD
};
enum scene_tv { SCENE_TV_OFF, SCENE_TV_ON, SCENE_TV_DAMAGE, SCENE_TV_TEST, SCENE_TV_CAMERA = 0x100 };
/* Of the damage. */
enum { DAMAGE_ENGINE_LEFT, DAMAGE_ENGINE_RIGHT, DAMAGE_SAS, DAMAGE_CONTROL, DAMAGE_FUEL, DAMAGE_GUN,
       DAMAGE_AIRFRAME, DAMAGE_HUD, DAMAGE_GEAR, DAMAGE_KINDS };
/* Of a colour, r | g << 8 | b << 16. The sun lights faces with it. */
#define SCENE_LIT 0x1000000u
#define SCENE_GLOW 0x2000000u
/* It glows as a lamp does, not as the sky. */
#define SCENE_LAMP 0x4000000u
/* Among the flags of a face. */
#define SCENE_ON_FACE 0x8000u
#define SCENE_NO_SUN 0xffffffffu
/* The whole sky is the inside of a cloud. */
#define SCENE_IN_CLOUDS 0x80000000u

enum { SCENE_TERRAIN, SCENE_FLAT, SCENE_SHADOW, SCENE_SOLID,
       SCENE_BILLBOARD /* turned to the camera */, SCENE_SHELL,
       SCENE_CANOPY, SCENE_HILL, SCENE_STARS, SCENE_KINDS,
       SCENE_OWN = 0x100, SCENE_OWN_LOAD = 0x200, SCENE_UNSEEN = 0x400 };
enum { SCENE_MARK_LINE, SCENE_MARK_DASHED /* 2 pixels of 4 */, SCENE_MARK_GLYPH, SCENE_MARK_LADDER,
       SCENE_MARK_KINDS, SCENE_MARK_MOVES = 0x100, SCENE_MARK_ON_LADDER = 0x200 };
enum { SCENE_MARK_WORDS = 3, SCENE_GLYPH_BYTES = 3, SCENE_GLYPH_ROWS = 24, SCENE_HUD_WORDS = 8192 };
enum { SCENE_BAND_LIMIT = 8, SCENE_LEVEL = 6000 };
enum { SCENE_OBJECT_WORDS = 10, SCENE_MESH_WORDS = 4 };
enum { SCENE_SLOTS = 4096, SCENE_COLOUR_LIMIT = 2048, SCENE_WORD_LIMIT = 1 << 20,
       SCENE_VERTEX_LIMIT = 8192, SCENE_FACE_LIMIT = 8192, SCENE_INDEX_LIMIT = 65535 };

#endif
