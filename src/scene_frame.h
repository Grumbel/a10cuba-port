/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef A10_SCENE_FRAME_H
#define A10_SCENE_FRAME_H

/* What there is in the world, for a host that draws it by itself. With
 * OPTION_POLYGONS 2 the runner sends {SCENE_FRAME, words, objects} and that
 * many 32-bit words before each frame: the head, the colours, the new meshes
 * and the objects. Shorts are packed in pairs, the first one low.
 *
 * Objects outside of the view are included, and always with their most
 * detailed mesh. Only billboards are turned for the present camera.
 *
 * Mesh: {slot, vertices | faces << 16, indices, exponent}, x,y,z shorts for
 * each vertex, the same for the normal (Q14) of each face, {flags | indices
 * << 16, colour} for each face, and the vertex numbers of all faces as shorts.
 * Each group is padded to whole words. Multiply vertices by 2^-exponent. The
 * mesh replaces the one that was in the slot. Faces have the flags of the
 * database (docs/mission-format.md); hidden ones are left out.
 *
 * Object: {slot | kind << 16, 9 shorts and a zero, x, y, z, identity}. The
 * identity is the same in the next message, never 0. The shorts are
 * the local axes X, Y, Z in the world (Q14), the position is relative to the
 * camera. Flat and shadow objects are in the order to paint them.
 * While a headset asks for frames there is also the cockpit's shell. It is
 * upright and has a camera of its own at zero, whose rows are in place of the
 * axes. They lead to the seat's space (vr_protocol.h). */
#define SCENE_FRAME 0xa10f0007u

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
    SCENE_HEAD = SCENE_GLOW_GLASS + 2
};
/* Of a colour, r | g << 8 | b << 16. The sun lights faces with it. */
#define SCENE_LIT 0x1000000u
#define SCENE_GLOW 0x2000000u

enum { SCENE_TERRAIN, SCENE_FLAT, SCENE_SHADOW, SCENE_SOLID,
       SCENE_BILLBOARD /* turned to the camera */, SCENE_SHELL, SCENE_KINDS };
enum { SCENE_OBJECT_WORDS = 10, SCENE_MESH_WORDS = 4 };
enum { SCENE_SLOTS = 4096, SCENE_COLOUR_LIMIT = 2048, SCENE_WORD_LIMIT = 1 << 20,
       SCENE_VERTEX_LIMIT = 8192, SCENE_FACE_LIMIT = 8192, SCENE_INDEX_LIMIT = 65535 };

#endif
