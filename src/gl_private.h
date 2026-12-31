/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef A10_GL_PRIVATE_H
#define A10_GL_PRIVATE_H

#include "model_gl.h"

#include <stddef.h>

/* Shared by the parts of the OpenGL backend: model_gl.c and scene_gl.c. */

/* GLES 2 enums. Desktop GL 3.3 uses the same values for this subset. */
enum {
    GL_DEPTH_BUFFER_BIT = 0x00000100,
    GL_STENCIL_BUFFER_BIT = 0x00000400,
    GL_COLOR_BUFFER_BIT = 0x00004000,
    GL_LESS = 0x0201,
    GL_LEQUAL = 0x0203,
    GL_NOTEQUAL = 0x0205,
    GL_ALWAYS = 0x0207,
    GL_FRONT = 0x0404,
    GL_BACK = 0x0405,
    GL_KEEP = 0x1E00,
    GL_REPLACE = 0x1E01,
    GL_EQUAL = 0x0202,
    GL_INCR_WRAP = 0x8507,
    GL_DECR_WRAP = 0x8508,
    GL_STENCIL_TEST = 0x0B90,
    GL_POLYGON_OFFSET_FILL = 0x8037,
    GL_SRC_ALPHA = 0x0302,
    GL_ONE_MINUS_SRC_ALPHA = 0x0303,
    GL_CCW = 0x0901,
    GL_CULL_FACE = 0x0B44,
    GL_DEPTH_TEST = 0x0B71,
    GL_BLEND = 0x0BE2,
    GL_DITHER = 0x0BD0,
    GL_UNPACK_ALIGNMENT = 0x0CF5,
    GL_PACK_ALIGNMENT = 0x0D05,
    GL_TEXTURE_2D = 0x0DE1,
    GL_UNSIGNED_BYTE = 0x1401,
    GL_FLOAT = 0x1406,
    GL_RED = 0x1903,
    GL_R8 = 0x8229,
    GL_RGBA = 0x1908,
    GL_NEAREST = 0x2600,
    GL_LINEAR = 0x2601,
    GL_TEXTURE_MAG_FILTER = 0x2800,
    GL_TEXTURE_MIN_FILTER = 0x2801,
    GL_TEXTURE_WRAP_S = 0x2802,
    GL_TEXTURE_WRAP_T = 0x2803,
    GL_CLAMP_TO_EDGE = 0x812F,
    GL_TEXTURE0 = 0x84C0,
    GL_RGBA8 = 0x8058,
    GL_RGBA16F = 0x881A,
    GL_DEPTH_COMPONENT16 = 0x81A5,
    GL_DEPTH_COMPONENT24 = 0x81A6,
    GL_DEPTH24_STENCIL8 = 0x88F0,
    GL_ARRAY_BUFFER = 0x8892,
    GL_STATIC_DRAW = 0x88E4,
    GL_STREAM_DRAW = 0x88E0,
    GL_FRAGMENT_SHADER = 0x8B30,
    GL_VERTEX_SHADER = 0x8B31,
    GL_COMPILE_STATUS = 0x8B81,
    GL_LINK_STATUS = 0x8B82,
    GL_INFO_LOG_LENGTH = 0x8B84,
    GL_FRAMEBUFFER = 0x8D40,
    GL_READ_FRAMEBUFFER = 0x8CA8,
    GL_DRAW_FRAMEBUFFER = 0x8CA9,
    GL_LINEAR_MIPMAP_LINEAR = 0x2703,
    GL_RENDERBUFFER = 0x8D41,
    GL_COLOR_ATTACHMENT0 = 0x8CE0,
    GL_DEPTH_ATTACHMENT = 0x8D00,
    GL_DEPTH_STENCIL_ATTACHMENT = 0x821A,
    GL_FRAMEBUFFER_COMPLETE = 0x8CD5,
    GL_VERSION = 0x1F02,
    GL_RENDERER = 0x1F01,
    GL_PROGRAM_POINT_SIZE = 0x8642,
    GL_POINTS = 0,
    GL_ONE = 1,
    GL_LINES = 0x0001,
    GL_TRIANGLES = 0x0004,
    GL_TRIANGLE_STRIP = 0x0005
};

typedef struct {
    void (*Clear)(unsigned mask);
    void (*ClearColor)(float r, float g, float b, float a);
    void (*Viewport)(int x, int y, int w, int h);
    void (*Enable)(unsigned cap);
    void (*Disable)(unsigned cap);
    void (*DepthFunc)(unsigned func);
    void (*ColorMask)(unsigned char r, unsigned char g, unsigned char b, unsigned char a);
    void (*DepthMask)(unsigned char enabled);
    void (*StencilFunc)(unsigned func, int ref, unsigned mask);
    void (*StencilMask)(unsigned mask);
    void (*StencilOpSeparate)(unsigned face, unsigned stencil_fails, unsigned depth_fails, unsigned passes);
    void (*PolygonOffset)(float factor, float units);
    void (*FrontFace)(unsigned mode);
    void (*BlendFunc)(unsigned sfactor, unsigned dfactor);
    void (*DrawArrays)(unsigned mode, int first, int count);
    void (*GenBuffers)(int n, unsigned *buffers);
    void (*BindBuffer)(unsigned target, unsigned buffer);
    void (*BufferData)(unsigned target, ptrdiff_t size, const void *data,
                       unsigned usage);
    void (*DeleteBuffers)(int n, const unsigned *buffers);
    void (*EnableVertexAttribArray)(unsigned index);
    void (*DisableVertexAttribArray)(unsigned index);
    void (*VertexAttribPointer)(unsigned index, int size, unsigned type,
                                unsigned char normalized, int stride,
                                const void *pointer);
    unsigned (*CreateShader)(unsigned type);
    void (*ShaderSource)(unsigned shader, int count, const char *const *string,
                         const int *length);
    void (*CompileShader)(unsigned shader);
    void (*GetShaderiv)(unsigned shader, unsigned pname, int *params);
    void (*GetShaderInfoLog)(unsigned shader, int bufSize, int *length,
                             char *infoLog);
    void (*DeleteShader)(unsigned shader);
    unsigned (*CreateProgram)(void);
    void (*AttachShader)(unsigned program, unsigned shader);
    void (*BindAttribLocation)(unsigned program, unsigned index, const char *name);
    void (*LinkProgram)(unsigned program);
    void (*GetProgramiv)(unsigned program, unsigned pname, int *params);
    void (*GetProgramInfoLog)(unsigned program, int bufSize, int *length,
                              char *infoLog);
    void (*UseProgram)(unsigned program);
    void (*DeleteProgram)(unsigned program);
    int (*GetUniformLocation)(unsigned program, const char *name);
    void (*UniformMatrix4fv)(int location, int count, unsigned char transpose,
                             const float *value);
    void (*Uniform1f)(int location, float v0);
    void (*Uniform1i)(int location, int v0);
    void (*Uniform3f)(int location, float x, float y, float z);
    void (*GenTextures)(int n, unsigned *textures);
    void (*BindTexture)(unsigned target, unsigned texture);
    void (*TexImage2D)(unsigned target, int level, int internalformat, int width,
                       int height, int border, unsigned format, unsigned type,
                       const void *pixels);
    void (*TexParameteri)(unsigned target, unsigned pname, int param);
    void (*DeleteTextures)(int n, const unsigned *textures);
    void (*ActiveTexture)(unsigned texture);
    void (*PixelStorei)(unsigned pname, int param);
    void (*ReadPixels)(int x, int y, int width, int height, unsigned format,
                       unsigned type, void *pixels);
    const unsigned char *(*GetString)(unsigned name);
    unsigned (*GetError)(void);
    void (*GenFramebuffers)(int n, unsigned *framebuffers);
    void (*BindFramebuffer)(unsigned target, unsigned framebuffer);
    void (*FramebufferTexture2D)(unsigned target, unsigned attachment,
                                 unsigned textarget, unsigned texture, int level);
    unsigned (*CheckFramebufferStatus)(unsigned target);
    void (*DeleteFramebuffers)(int n, const unsigned *framebuffers);
    void (*GenRenderbuffers)(int n, unsigned *renderbuffers);
    void (*BindRenderbuffer)(unsigned target, unsigned renderbuffer);
    void (*RenderbufferStorage)(unsigned target, unsigned internalformat,
                                int width, int height);
    void (*FramebufferRenderbuffer)(unsigned target, unsigned attachment,
                                    unsigned renderbuffertarget,
                                    unsigned renderbuffer);
    void (*RenderbufferStorageMultisample)(unsigned target, int samples, unsigned internalformat,
                                           int width, int height);
    void (*BlitFramebuffer)(int x0, int y0, int x1, int y1, int to_x0, int to_y0, int to_x1,
                            int to_y1, unsigned mask, unsigned filter);
    void (*GenerateMipmap)(unsigned target);
    void (*DeleteRenderbuffers)(int n, const unsigned *renderbuffers);
    void (*GenVertexArrays)(int n, unsigned *arrays);
    void (*BindVertexArray)(unsigned array);
    void (*DeleteVertexArrays)(int n, const unsigned *arrays);
} GlFns;

typedef struct {
    unsigned vbo;
    int triangle_verts;
    int point_count;
} GlMesh;

struct GlView {
    SDL_Window *window;
    SDL_GLContext ctx;
    bool owns_window;
    unsigned flight_prog, scene_prog, flight_tex[3];
    unsigned layers;            /* the revision that flight_tex has, 0 for none */
    bool layers_texts;          /* only with its texts */
    int u_tint, u_origin, u_focal, u_scale, u_eye, u_flip;
    int u_eye_light, u_flight_light, u_ground;
    int u_eye_sky, u_flight_sky, sky_index;
    Vec3 ground;
    GlMesh stream;
    struct SceneGl *scene;      /* scene_gl.c */
    struct HudGl *hud;
    struct TvGl *tv;
    struct CockpitGl *cockpit;  /* cockpit_gl.c */
    bool cockpit_on, window_cockpit;    /* wanted in the headset, in the window */
    int cockpit_shake[2];       /* of the view in the window: pixels right and down */
    unsigned smooth_fbo, smooth_colour, smooth_depth;   /* with 4 samples */
    int smooth_w, smooth_h;
    bool no_smooth;
    bool scene_on, shadows;     /* thrown by the sun, instead of the game's flat ones */
    Vec3 air;                   /* the colour of the distance */
    unsigned rgb_prog;
    int u_rgb_glass[3];
    Mesh frame;
    int vcap, tcap;
    GlFns gl;
    int es;
    int internal_rgba;
    unsigned depth_format;
    const char *name;
    char detail[256];
    unsigned mesh_prog;
    unsigned tex_prog;
    int u_anchor, u_mvp, u_right, u_up, u_fwd, u_lamp, u_wire, u_hide_back, u_tex;
    unsigned vao;
    GlMesh *meshes;
    int nmeshes;
    unsigned blit_vbo;
    unsigned fbo;
    unsigned color;
    unsigned depth;
    int fbo_w;
    int fbo_h;
    int uploaded;
    unsigned hud_tex;
    int hud_w;
    char hud_status[256];
    char hud_help[256];
    GlOverlay overlays[4];
    int noverlays;
    unsigned overlay_tex[3], overlay_revision[3];
    void (*capture)(const uint32_t *pixels, int width, int height);
};

/* ATTRIBS name the first COUNT vertex attributes; null if the shader does. */
int gl_link(GlView *v, const char *vs_src, const char *fs_src,
            const char *const *attribs, int count, unsigned *out);
int gl_uniform(GlView *v, unsigned prog, const char *name);
int gl_ok(GlView *v, const char *what);
void gl_bind_vao(GlView *v);

/* What the simulation says is in the world (scene_frame.h), drawn without
 * the game's renderer. */
int scene_gl_open(GlView *v);
void scene_gl_close(GlView *v);
/* Take a message without its three words. The context must be current. */
int scene_gl_read(GlView *v, const uint32_t *words, unsigned count);
/* Draw into the current framebuffer, over a cleared depth buffer. The view is
 * the head of a polygon stream (live_frame.h). */
int scene_gl_draw(GlView *v, int width, int height, const uint32_t *view);
/* Whether that has our cockpit instead of the game's canopy. */
bool scene_gl_has_cockpit(const GlView *v);
/* The same for an eye of the headset, with the cockpit's shell over it. */
int scene_gl_draw_eye(GlView *v, int width, const GlEye *eye);
/* Show the world of NOW (SDL_GetTicksNS in ms), between the last two messages.
 * After reading one it is as in that message. */
void scene_gl_time(GlView *v, double now);
/* In columns of a 4x4 matrix, from a colour in the open to the same behind the
 * HUD's glass. In what scene_gl_draw has drawn, glowing colours have an alpha
 * of 0.75 and those of lamps of 0.5. */
enum scene_light { SCENE_PLAIN, SCENE_GLOWING, SCENE_SHINING };
void scene_gl_glass(const GlView *v, enum scene_light light, float to[16]);
/* The scene as behind that glass. POINTS is the size of a dot in pixels. */
void scene_gl_draw_tv(GlView *v, const GlEye *eye, float points);
/* The time between the last two messages: 0 the one before, 1 the last one. */
float scene_gl_part(const GlView *v);
/* In columns of a 4x4 matrix, from what the camera of the last message sees to
 * what it sees at the time that is shown. */
void scene_gl_turn(const GlView *v, float turn[16]);

/* The cockpit for the headset (cockpit_gl.c). */
int cockpit_gl_open(GlView *v);
void cockpit_gl_close(GlView *v);
void cockpit_gl_panel(GlView *v, const GlPanel *panel);
/* Whether there is a panel for the window or for the headset. */
bool cockpit_gl_ready(const GlView *v, bool window);
/* Over everything. The rows of SEAT lead from the cockpit to the eye's seat
 * space. The sun is a direction in the cockpit, or 0. GLASS: with that of the
 * HUD. */
void cockpit_gl_draw(GlView *v, const GlEye *eye, const float seat[9], Vec3 sun, Vec3 gain,
                     Vec3 shift, bool glass);
/* The planes from the eye through the edges of that glass, which looks inside.
 * False without one. */
bool cockpit_gl_glass(const GlView *v, const GlEye *eye, const float seat[9], float planes[6][3]);
/* How bright white marks of the panel are: 1 by day. */
float cockpit_gl_day(const GlView *v);
/* The small screen of the same message (tv_gl.c). */
int tv_gl_open(GlView *v);
void tv_gl_close(GlView *v);
bool tv_gl_read(GlView *v, const uint32_t *head);
/* Draw its picture for the present time. Leaves framebuffer 0. */
void tv_gl_update(GlView *v);
unsigned tv_gl_texture(const GlView *v);
/* If it shows the camera: left from the middle of the game's picture, top,
 * width and height, and what is cut off the corners. */
bool tv_gl_place(const GlView *v, float place[4], float *corner);
/* The head-up display of the same message (hud_gl.c). */
int hud_gl_open(GlView *v);
void hud_gl_close(GlView *v);
/* Returns how many of the words the marks had, or -1. */
int hud_gl_read(GlView *v, const uint32_t *head, const uint32_t *words, unsigned count);
/* Draw it over a picture of the game's size. */
void hud_gl_draw(GlView *v, int width, int height, const unsigned char *palette);
/* The same for the headset. The matrix, in columns, takes a direction (right,
 * up, 1) of the seat. GLASS is how far the display is from its place for an
 * eye in the middle, in distances of the glass. */
void hud_gl_draw_eye(GlView *v, const float matrix[16], const float glass[3],
                     const unsigned char *palette);

#endif
