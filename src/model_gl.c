/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "model_gl.h"
#include "gl_private.h"
#include "live_frame.h"

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>


#define LIGHT_MAIN \
    "void main() {\n" \
    "  gl_Position = u_mvp * vec4(a_pos, 1.0);\n" \
    "  gl_PointSize = a_pixels > 0.0 ? a_pixels :\n" \
    "      (gl_Position.w < 4001.0 ? 3.0 : gl_Position.w < 9001.0 ? 2.0 : 1.0);\n" \
    "  gl_Position.y += u_anchor * gl_PointSize * gl_Position.w;\n" \
    "  vec3 n = vec3(dot(a_n, u_right), dot(a_n, u_up), dot(a_n, u_fwd));\n" \
    "  v_face = vec2(a_two_sided, dot(n, n) > 0.0 ? -n.z : 1.0);\n" \
    "  float light = 1.0;\n" \
    "  if (u_wire == 0 && a_lit > 0.5) {\n" \
    "    float len2 = dot(n, n);\n" \
    "    if (len2 > 0.0) n *= inversesqrt(len2);\n" \
    "    float nd = dot(n, u_lamp);\n" \
    "    if (nd < 0.0) nd = 0.0;\n" \
    "    light = 0.32 + 0.68 * nd;\n" \
    "  }\n" \
    "  v_color = min(a_color * light, vec3(1.0));\n" \
    "}\n"

/* Lighting matches shade() in model_viewer.c. */
static const char *MESH_VS_ES =
    "#version 100\n"
    "attribute vec3 a_pos;\n"
    "attribute vec3 a_n;\n"
    "attribute vec3 a_color;\n"
    "attribute float a_lit;\n"
    "attribute float a_pixels;\n"
    "attribute float a_two_sided;\n"
    "uniform mat4 u_mvp;\n"
    "uniform float u_anchor;\n"
    "uniform vec3 u_right;\n"
    "uniform vec3 u_up;\n"
    "uniform vec3 u_fwd;\n"
    "uniform vec3 u_lamp;\n"
    "uniform mediump int u_wire;\n"
    "varying mediump vec3 v_color;\n"
    "varying mediump vec2 v_face;\n"
    LIGHT_MAIN;

static const char *MESH_FS_ES =
    "#version 100\n"
    "precision mediump float;\n"
    "varying mediump vec3 v_color;\n"
    "varying mediump vec2 v_face;\n"
    "uniform int u_hide_back;\n"
    "uniform mediump int u_wire;\n"
    "void main() {\n"
    "  if (u_hide_back != 0 && v_face.x < 0.5 &&\n"
    "      (u_wire != 0 ? v_face.y <= 0.0 : !gl_FrontFacing)) discard;\n"
    "  gl_FragColor = vec4(v_color, 1.0);\n"
    "}\n";

static const char *MESH_VS_GL =
    "#version 330 core\n"
    "in vec3 a_pos;\n"
    "in vec3 a_n;\n"
    "in vec3 a_color;\n"
    "in float a_lit;\n"
    "in float a_pixels;\n"
    "in float a_two_sided;\n"
    "uniform mat4 u_mvp;\n"
    "uniform float u_anchor;\n"
    "uniform vec3 u_right;\n"
    "uniform vec3 u_up;\n"
    "uniform vec3 u_fwd;\n"
    "uniform vec3 u_lamp;\n"
    "uniform int u_wire;\n"
    "out vec3 v_color;\n"
    "out vec2 v_face;\n"
    LIGHT_MAIN;

static const char *MESH_FS_GL =
    "#version 330 core\n"
    "in vec3 v_color;\n"
    "in vec2 v_face;\n"
    "uniform int u_hide_back;\n"
    "uniform int u_wire;\n"
    "out vec4 frag_color;\n"
    "void main() {\n"
    "  if (u_hide_back != 0 && v_face.x < 0.5 &&\n"
    "      (u_wire != 0 ? v_face.y <= 0.0 : !gl_FrontFacing)) discard;\n"
    "  frag_color = vec4(v_color, 1.0);\n"
    "}\n";

static const char *TEX_VS_ES =
    "#version 100\n"
    "attribute vec2 a_pos;\n"
    "attribute vec2 a_uv;\n"
    "varying mediump vec2 v_uv;\n"
    "void main() {\n"
    "  gl_Position = vec4(a_pos, 0.0, 1.0);\n"
    "  v_uv = a_uv;\n"
    "}\n";

static const char *TEX_FS_ES =
    "#version 100\n"
    "precision mediump float;\n"
    "varying mediump vec2 v_uv;\n"
    "uniform sampler2D u_tex;\n"
    "void main() {\n"
    "  gl_FragColor = texture2D(u_tex, v_uv);\n"
    "}\n";

static const char *TEX_VS_GL =
    "#version 330 core\n"
    "in vec2 a_pos;\n"
    "in vec2 a_uv;\n"
    "out vec2 v_uv;\n"
    "void main() {\n"
    "  gl_Position = vec4(a_pos, 0.0, 1.0);\n"
    "  v_uv = a_uv;\n"
    "}\n";

static const char *TEX_FS_GL =
    "#version 330 core\n"
    "in vec2 v_uv;\n"
    "uniform sampler2D u_tex;\n"
    "out vec4 frag_color;\n"
    "void main() {\n"
    "  frag_color = texture(u_tex, v_uv);\n"
    "}\n";

typedef struct {
    float px, py, pz;
    float nx, ny, nz;
    float r, g, b;
    float lit, pixels, two_sided;
} GpuVert;

_Static_assert(sizeof(GpuVert) == 12 * sizeof(float), "gpu vertex packing");
_Static_assert(sizeof(SDL_FunctionPointer) == sizeof(void (*)(void)),
               "SDL function pointer");



static int load_procs(GlView *v, int need_vao)
{
#define LOAD(fn, entry) \
    do { \
        SDL_FunctionPointer sym = SDL_GL_GetProcAddress(entry); \
        if (!sym) { \
            SDL_SetError("missing %s", entry); \
            return -1; \
        } \
        memcpy(&v->gl.fn, &sym, sizeof v->gl.fn); \
    } while (0)
#define LOAD_OPT(fn, entry) \
    do { \
        SDL_FunctionPointer sym = SDL_GL_GetProcAddress(entry); \
        if (sym) { \
            memcpy(&v->gl.fn, &sym, sizeof v->gl.fn); \
        } \
    } while (0)

    LOAD(Clear, "glClear");
    LOAD(ClearColor, "glClearColor");
    LOAD(Viewport, "glViewport");
    LOAD(Enable, "glEnable");
    LOAD(Disable, "glDisable");
    LOAD(DepthFunc, "glDepthFunc");
    LOAD(ColorMask, "glColorMask");
    LOAD(DepthMask, "glDepthMask");
    LOAD(StencilFunc, "glStencilFunc");
    LOAD(StencilMask, "glStencilMask");
    LOAD(StencilOpSeparate, "glStencilOpSeparate");
    LOAD(PolygonOffset, "glPolygonOffset");
    LOAD(FrontFace, "glFrontFace");
    LOAD(BlendFunc, "glBlendFunc");
    LOAD(DrawArrays, "glDrawArrays");
    LOAD(GenBuffers, "glGenBuffers");
    LOAD(BindBuffer, "glBindBuffer");
    LOAD(BufferData, "glBufferData");
    LOAD(DeleteBuffers, "glDeleteBuffers");
    LOAD(EnableVertexAttribArray, "glEnableVertexAttribArray");
    LOAD(DisableVertexAttribArray, "glDisableVertexAttribArray");
    LOAD(VertexAttribPointer, "glVertexAttribPointer");
    LOAD(CreateShader, "glCreateShader");
    LOAD(ShaderSource, "glShaderSource");
    LOAD(CompileShader, "glCompileShader");
    LOAD(GetShaderiv, "glGetShaderiv");
    LOAD(GetShaderInfoLog, "glGetShaderInfoLog");
    LOAD(DeleteShader, "glDeleteShader");
    LOAD(CreateProgram, "glCreateProgram");
    LOAD(AttachShader, "glAttachShader");
    LOAD(BindAttribLocation, "glBindAttribLocation");
    LOAD(LinkProgram, "glLinkProgram");
    LOAD(GetProgramiv, "glGetProgramiv");
    LOAD(GetProgramInfoLog, "glGetProgramInfoLog");
    LOAD(UseProgram, "glUseProgram");
    LOAD(DeleteProgram, "glDeleteProgram");
    LOAD(GetUniformLocation, "glGetUniformLocation");
    LOAD(UniformMatrix4fv, "glUniformMatrix4fv");
    LOAD(Uniform1f, "glUniform1f");
    LOAD(Uniform1i, "glUniform1i");
    LOAD(Uniform3f, "glUniform3f");
    LOAD(GenTextures, "glGenTextures");
    LOAD(BindTexture, "glBindTexture");
    LOAD(TexImage2D, "glTexImage2D");
    LOAD(TexParameteri, "glTexParameteri");
    LOAD(DeleteTextures, "glDeleteTextures");
    LOAD(ActiveTexture, "glActiveTexture");
    LOAD(PixelStorei, "glPixelStorei");
    LOAD(ReadPixels, "glReadPixels");
    LOAD(GetString, "glGetString");
    LOAD(GetError, "glGetError");
    LOAD(GenFramebuffers, "glGenFramebuffers");
    LOAD(BindFramebuffer, "glBindFramebuffer");
    LOAD(FramebufferTexture2D, "glFramebufferTexture2D");
    LOAD(CheckFramebufferStatus, "glCheckFramebufferStatus");
    LOAD(DeleteFramebuffers, "glDeleteFramebuffers");
    LOAD(GenRenderbuffers, "glGenRenderbuffers");
    LOAD(BindRenderbuffer, "glBindRenderbuffer");
    LOAD(RenderbufferStorage, "glRenderbufferStorage");
    LOAD(FramebufferRenderbuffer, "glFramebufferRenderbuffer");
    LOAD_OPT(RenderbufferStorageMultisample, "glRenderbufferStorageMultisample");
    LOAD_OPT(BlitFramebuffer, "glBlitFramebuffer");
    LOAD_OPT(GenerateMipmap, "glGenerateMipmap");
    LOAD(DeleteRenderbuffers, "glDeleteRenderbuffers");
    LOAD_OPT(GenVertexArrays, "glGenVertexArrays");
    LOAD_OPT(BindVertexArray, "glBindVertexArray");
    LOAD_OPT(DeleteVertexArrays, "glDeleteVertexArrays");
#undef LOAD
#undef LOAD_OPT
    if (need_vao && (!v->gl.GenVertexArrays || !v->gl.BindVertexArray ||
                     !v->gl.DeleteVertexArrays)) {
        SDL_SetError("missing glGenVertexArrays");
        return -1;
    }
    return 0;
}

static void forget_error(GlView *v)
{
    if (v->gl.GetError) {
        while (v->gl.GetError() != 0) {
        }
    }
}

int gl_ok(GlView *v, const char *what)
{
    unsigned err;
    if (!v->gl.GetError) {
        return 0;
    }
    err = v->gl.GetError();
    if (err == 0) {
        return 0;
    }
    SDL_SetError("%s failed (0x%x)", what, err);
    return -1;
}

static void fail_view(GlView *v)
{
    char saved[320];
    snprintf(saved, sizeof saved, "%s", SDL_GetError());
    gl_view_destroy(v);
    SDL_SetError("%s", saved);
}

static int compile_one(GlView *v, unsigned type, const char *src, unsigned *out)
{
    const char *const lines = src;
    unsigned shader = v->gl.CreateShader(type);
    int ok = 0;
    v->gl.ShaderSource(shader, 1, &lines, NULL);
    v->gl.CompileShader(shader);
    v->gl.GetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[1024];
        log[0] = '\0';
        v->gl.GetShaderInfoLog(shader, (int)sizeof log, NULL, log);
        fprintf(stderr, "shader:\n%s\n", log);
        v->gl.DeleteShader(shader);
        SDL_SetError("shader compile failed");
        return -1;
    }
    *out = shader;
    return 0;
}

int gl_link(GlView *v, const char *vs_src, const char *fs_src,
                        const char *const *attribs, int nattribs, unsigned *out)
{
    unsigned vs = 0;
    unsigned fs = 0;
    unsigned prog;
    int ok = 0;
    int i;
    if (compile_one(v, GL_VERTEX_SHADER, vs_src, &vs) != 0) {
        return -1;
    }
    if (compile_one(v, GL_FRAGMENT_SHADER, fs_src, &fs) != 0) {
        v->gl.DeleteShader(vs);
        return -1;
    }
    prog = v->gl.CreateProgram();
    v->gl.AttachShader(prog, vs);
    v->gl.AttachShader(prog, fs);
    for (i = 0; i < nattribs; ++i) {
        v->gl.BindAttribLocation(prog, (unsigned)i, attribs[i]);
    }
    v->gl.LinkProgram(prog);
    v->gl.DeleteShader(vs);
    v->gl.DeleteShader(fs);
    v->gl.GetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[1024];
        log[0] = '\0';
        v->gl.GetProgramInfoLog(prog, (int)sizeof log, NULL, log);
        fprintf(stderr, "link:\n%s\n", log);
        v->gl.DeleteProgram(prog);
        SDL_SetError("shader link failed");
        return -1;
    }
    *out = prog;
    return 0;
}

int gl_uniform(GlView *v, unsigned prog, const char *name)
{
    int loc = v->gl.GetUniformLocation(prog, name);
    if (loc < 0) {
        SDL_SetError("missing uniform %s", name);
        return -1;
    }
    return loc;
}

void gl_bind_vao(GlView *v)
{
    if (v->gl.BindVertexArray && v->vao) {
        v->gl.BindVertexArray(v->vao);
    }
}

static void tex_params(GlView *v)
{
    v->gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    v->gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    v->gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    v->gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}

static int ensure_fbo(GlView *v, int width, int height)
{
    unsigned status;
    if (v->fbo && v->fbo_w == width && v->fbo_h == height) {
        return 0;
    }
    if (!v->fbo) {
        v->gl.GenFramebuffers(1, &v->fbo);
        v->gl.GenTextures(1, &v->color);
        v->gl.GenRenderbuffers(1, &v->depth);
    }
    v->gl.BindTexture(GL_TEXTURE_2D, v->color);
    /* In flight colours can be brighter than white until the glass is over them. */
    v->gl.TexImage2D(GL_TEXTURE_2D, 0, v->scene ? GL_RGBA16F : v->internal_rgba, width, height, 0,
                     GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    tex_params(v);
    v->gl.BindRenderbuffer(GL_RENDERBUFFER, v->depth);
    /* The scene also needs a stencil. */
    v->gl.RenderbufferStorage(GL_RENDERBUFFER, v->scene ? GL_DEPTH24_STENCIL8 : v->depth_format,
                              width, height);
    v->gl.BindFramebuffer(GL_FRAMEBUFFER, v->fbo);
    v->gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                               v->color, 0);
    v->gl.FramebufferRenderbuffer(GL_FRAMEBUFFER, v->scene ? GL_DEPTH_STENCIL_ATTACHMENT : GL_DEPTH_ATTACHMENT,
                                  GL_RENDERBUFFER, v->depth);
    status = v->gl.CheckFramebufferStatus(GL_FRAMEBUFFER);
    if (status != GL_FRAMEBUFFER_COMPLETE) {
        SDL_SetError("framebuffer incomplete (0x%x)", status);
        return -1;
    }
    v->fbo_w = width;
    v->fbo_h = height;
    return gl_ok(v, "framebuffer");
}

/* A framebuffer of the same size with smooth edges, for resolve(). */
static bool bind_smooth(GlView *v, int width, int height)
{
    if (v->no_smooth) return false;
    if (!v->smooth_fbo) {
        v->gl.GenFramebuffers(1, &v->smooth_fbo);
        v->gl.GenRenderbuffers(1, &v->smooth_colour);
        v->gl.GenRenderbuffers(1, &v->smooth_depth);
    }
    v->gl.BindFramebuffer(GL_FRAMEBUFFER, v->smooth_fbo);
    if (v->smooth_w == width && v->smooth_h == height) return true;
    v->gl.BindRenderbuffer(GL_RENDERBUFFER, v->smooth_colour);
    v->gl.RenderbufferStorageMultisample(GL_RENDERBUFFER, 4, GL_RGBA16F, width, height);
    v->gl.FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER,
                                  v->smooth_colour);
    v->gl.BindRenderbuffer(GL_RENDERBUFFER, v->smooth_depth);
    v->gl.RenderbufferStorageMultisample(GL_RENDERBUFFER, 4, GL_DEPTH24_STENCIL8, width, height);
    v->gl.FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER,
                                  v->smooth_depth);
    v->smooth_w = width;
    v->smooth_h = height;
    if (v->gl.CheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE &&
        gl_ok(v, "smooth edges") == 0) return true;
    fprintf(stderr, "OpenGL: no buffer for smooth edges\n");
    v->no_smooth = true;
    v->gl.BindFramebuffer(GL_FRAMEBUFFER, v->fbo);
    return false;
}

static void resolve(GlView *v)
{
    v->gl.BindFramebuffer(GL_READ_FRAMEBUFFER, v->smooth_fbo);
    v->gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER, v->fbo);
    v->gl.BlitFramebuffer(0, 0, v->fbo_w, v->fbo_h, 0, 0, v->fbo_w, v->fbo_h,
                          GL_COLOR_BUFFER_BIT, GL_NEAREST);
}

static void bind_mesh_attribs(GlView *v, unsigned vbo)
{
    const int stride = (int)sizeof(GpuVert);
    v->gl.BindBuffer(GL_ARRAY_BUFFER, vbo);
    v->gl.EnableVertexAttribArray(0);
    v->gl.EnableVertexAttribArray(1);
    v->gl.EnableVertexAttribArray(2);
    v->gl.EnableVertexAttribArray(3);
    v->gl.EnableVertexAttribArray(4);
    v->gl.EnableVertexAttribArray(5);
    v->gl.VertexAttribPointer(0, 3, GL_FLOAT, 0, stride,
                              (const void *)(uintptr_t)offsetof(GpuVert, px));
    v->gl.VertexAttribPointer(1, 3, GL_FLOAT, 0, stride,
                              (const void *)(uintptr_t)offsetof(GpuVert, nx));
    v->gl.VertexAttribPointer(2, 3, GL_FLOAT, 0, stride,
                              (const void *)(uintptr_t)offsetof(GpuVert, r));
    v->gl.VertexAttribPointer(3, 1, GL_FLOAT, 0, stride,
                              (const void *)(uintptr_t)offsetof(GpuVert, lit));
    v->gl.VertexAttribPointer(4, 1, GL_FLOAT, 0, stride,
                              (const void *)(uintptr_t)offsetof(GpuVert, pixels));
    v->gl.VertexAttribPointer(5, 1, GL_FLOAT, 0, stride,
                              (const void *)(uintptr_t)offsetof(GpuVert, two_sided));
}

static void write_vert(GpuVert *vert, Vec3 p, const Tri *tri)
{
    vert->px = p.x;
    vert->py = p.y;
    vert->pz = p.z;
    vert->nx = tri->normal.x;
    vert->ny = tri->normal.y;
    vert->nz = tri->normal.z;
    vert->r = tri->color.r;
    vert->g = tri->color.g;
    vert->b = tri->color.b;
    vert->lit = tri->lit ? 1.0f : 0.0f;
    vert->pixels = 1;
    vert->two_sided = tri->two_sided;
}

static int upload_mesh(GlView *v, GlMesh *gpu, const Mesh *mesh, bool stream)
{
    GpuVert *data;
    size_t tri_verts;
    size_t line_verts;
    int t;
    if (!mesh->ntris && !mesh->npoints) {
        return 0;
    }
    tri_verts = (size_t)mesh->ntris * 3u;
    line_verts = stream ? 0 : (size_t)mesh->ntris * 6u;
    size_t count = tri_verts + line_verts + (size_t)mesh->npoints;
    data = malloc(count * sizeof *data);
    if (!data) {
        SDL_SetError("out of memory");
        return -1;
    }
    /* Keep coplanar faces in database order. Splitting the buffer by
       sidedness would move two-sided backgrounds over their decals. */
    for (t = 0; t < mesh->ntris; ++t) {
        const Tri *tri = &mesh->tris[t];
        int idx[3];
        int k;
        GpuVert corner[3];
        idx[0] = tri->i0;
        idx[1] = tri->i1;
        idx[2] = tri->i2;
        for (k = 0; k < 3; ++k) {
            if (idx[k] < 0 || idx[k] >= mesh->nverts) {
                free(data);
                SDL_SetError("triangle index out of range");
                return -1;
            }
            write_vert(&corner[k], mesh->verts[idx[k]], tri);
        }
        memcpy(data + (size_t)t * 3, corner, sizeof corner);
        if (stream) continue;
        GpuVert *lines = data + tri_verts + (size_t)t * 6;
        for (k = 0; k < 3; ++k) {
            lines[k * 2] = corner[k];
            lines[k * 2 + 1] = corner[(k + 1) % 3];
        }
    }
    for (int i = 0; i < mesh->npoints; ++i) {
        const MeshPoint *point = &mesh->points[i];
        Vec3 p = mesh->verts[point->index];
        data[tri_verts + line_verts + i] = (GpuVert){
            p.x, p.y, p.z, 0, 0, 0,
            point->color.r, point->color.g, point->color.b, 0, point->pixels, 1
        };
    }
    gpu->point_count = mesh->npoints;
    if (!gpu->vbo) {
        v->gl.GenBuffers(1, &gpu->vbo);
    }
    gl_bind_vao(v);
    v->gl.BindBuffer(GL_ARRAY_BUFFER, gpu->vbo);
    v->gl.BufferData(GL_ARRAY_BUFFER,
                     (ptrdiff_t)(count * sizeof *data), data,
                     stream ? GL_STREAM_DRAW : GL_STATIC_DRAW);
    free(data);
    gpu->triangle_verts = mesh->ntris * 3;
    return gl_ok(v, "mesh upload");
}

static void draw_quad(GlView *v, float x0, float y0, float x1, float y1,
                      float u0, float v0, float u1, float v1)
{
    float data[16] = {
        x0, y0, u0, v0,
        x1, y0, u1, v0,
        x0, y1, u0, v1,
        x1, y1, u1, v1
    };
    v->gl.BindBuffer(GL_ARRAY_BUFFER, v->blit_vbo);
    v->gl.BufferData(GL_ARRAY_BUFFER, (ptrdiff_t)sizeof data, data, GL_STREAM_DRAW);
    v->gl.EnableVertexAttribArray(0);
    v->gl.EnableVertexAttribArray(1);
    v->gl.DisableVertexAttribArray(2);
    v->gl.DisableVertexAttribArray(3);
    v->gl.DisableVertexAttribArray(4);
    v->gl.DisableVertexAttribArray(5);
    v->gl.VertexAttribPointer(0, 2, GL_FLOAT, 0, (int)(4 * sizeof(float)),
                              (const void *)0);
    v->gl.VertexAttribPointer(1, 2, GL_FLOAT, 0, (int)(4 * sizeof(float)),
                              (const void *)(uintptr_t)(2 * sizeof(float)));
    v->gl.DrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

static int upload_hud(GlView *v, const char *status, const char *help, int width)
{
    SDL_Surface *surface;
    SDL_Renderer *renderer;
    unsigned char *packed;
    const char *help_text = help ? help : "";
    int y;
    if (!status || !status[0] || width <= 0) {
        return 0;
    }
    if (v->hud_w == width && strcmp(v->hud_status, status) == 0 &&
        strcmp(v->hud_help, help_text) == 0 && v->hud_tex) {
        return 1;
    }
    surface = SDL_CreateSurface(width, 30, SDL_PIXELFORMAT_RGBA32);
    if (!surface) {
        return -1;
    }
    renderer = SDL_CreateSoftwareRenderer(surface);
    if (!renderer) {
        SDL_DestroySurface(surface);
        return -1;
    }
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_NONE);
    SDL_SetRenderDrawColor(renderer, 0, 0, 0, 190);
    SDL_RenderClear(renderer);
    SDL_SetRenderDrawColor(renderer, 255, 255, 255, 255);
    SDL_RenderDebugText(renderer, 8, 6, status);
    if (help_text[0]) {
        SDL_RenderDebugText(renderer, 8, 16, help_text);
    }
    SDL_RenderPresent(renderer);
    SDL_DestroyRenderer(renderer);
    packed = malloc((size_t)width * 30u * 4u);
    if (!packed) {
        SDL_DestroySurface(surface);
        SDL_SetError("out of memory");
        return -1;
    }
    for (y = 0; y < 30; ++y) {
        const unsigned char *src = (const unsigned char *)surface->pixels +
                                   (size_t)(29 - y) * (size_t)surface->pitch;
        memcpy(packed + (size_t)y * (size_t)width * 4u, src, (size_t)width * 4u);
    }
    SDL_DestroySurface(surface);
    if (!v->hud_tex) {
        v->gl.GenTextures(1, &v->hud_tex);
    }
    v->gl.ActiveTexture(GL_TEXTURE0);
    v->gl.BindTexture(GL_TEXTURE_2D, v->hud_tex);
    v->gl.TexImage2D(GL_TEXTURE_2D, 0, v->internal_rgba, width, 30, 0, GL_RGBA,
                     GL_UNSIGNED_BYTE, packed);
    tex_params(v);
    free(packed);
    v->hud_w = width;
    snprintf(v->hud_status, sizeof v->hud_status, "%s", status);
    snprintf(v->hud_help, sizeof v->hud_help, "%s", help_text);
    return gl_ok(v, "hud") == 0 ? 1 : -1;
}

static void set_attrs(int es)
{
    SDL_GL_ResetAttributes();
    SDL_GL_SetAttribute(SDL_GL_RED_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_GREEN_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_BLUE_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_GL_SetAttribute(SDL_GL_MULTISAMPLEBUFFERS, 0);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK,
                        es ? SDL_GL_CONTEXT_PROFILE_ES : SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, es ? 2 : 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, es ? 0 : 3);
}

static int version_ok(const char *text, int es, int *es_major)
{
    int major = 0;
    int minor = 0;
    if (!text) {
        return 0;
    }
    if (strncmp(text, "OpenGL ES", 9) == 0) {
        if (!es || text[9] == '-') {
            return 0;
        }
        if (sscanf(text + 9, "%d.%d", &major, &minor) != 2 || major < 2) {
            return 0;
        }
        *es_major = major;
        return 1;
    }
    if (es) {
        return 0;
    }
    if (sscanf(text, "%d.%d", &major, &minor) != 2) {
        return 0;
    }
    return major > 3 || (major == 3 && minor >= 3);
}

static GlView *finish_view(SDL_Window *window, SDL_GLContext ctx, int es, bool owns_window)
{
    static const char *mesh_attrib[] = {"a_pos", "a_n", "a_color", "a_lit", "a_pixels",
                                        "a_two_sided"};
    static const char *tex_attrib[] = {"a_pos", "a_uv"};
    GlView *v = calloc(1, sizeof *v);
    const unsigned char *version;
    const unsigned char *device;
    const char *vs;
    const char *fs;
    const char *tvs;
    const char *tfs;
    int es_major = 2;
    int min_w;
    int min_h;
    if (!v) {
        SDL_GL_DestroyContext(ctx);
        if (owns_window) SDL_DestroyWindow(window);
        SDL_SetError("out of memory");
        return NULL;
    }
    v->owns_window = owns_window;
    v->window = window;
    v->ctx = ctx;
    if (!SDL_GL_MakeCurrent(window, ctx)) {
        fail_view(v);
        return NULL;
    }
    if (load_procs(v, !es) != 0) {
        fail_view(v);
        return NULL;
    }
    forget_error(v);
    version = v->gl.GetString(GL_VERSION);
    device = v->gl.GetString(GL_RENDERER);
    if (!version_ok(version ? (const char *)version : NULL, es, &es_major)) {
        SDL_SetError("unexpected GL version %s", version ? (const char *)version : "(null)");
        fail_view(v);
        return NULL;
    }
    v->es = es;
    v->internal_rgba = es ? GL_RGBA : GL_RGBA8;
    bool depth24 = !es || es_major >= 3 || SDL_GL_ExtensionSupported("GL_OES_depth24");
    v->depth_format = depth24 ? GL_DEPTH_COMPONENT24 : GL_DEPTH_COMPONENT16;
    v->name = es ? (es_major == 2 ? "gles2" : "gles3") : "opengl3.3";
    snprintf(v->detail, sizeof v->detail, "%s; %s",
             device ? (const char *)device : "unknown",
             version ? (const char *)version : "unknown");
    vs = es ? MESH_VS_ES : MESH_VS_GL;
    fs = es ? MESH_FS_ES : MESH_FS_GL;
    tvs = es ? TEX_VS_ES : TEX_VS_GL;
    tfs = es ? TEX_FS_ES : TEX_FS_GL;
    if (gl_link(v, vs, fs, mesh_attrib, 6, &v->mesh_prog) != 0 ||
        gl_link(v, tvs, tfs, tex_attrib, 2, &v->tex_prog) != 0) {
        fail_view(v);
        return NULL;
    }
    v->u_anchor = gl_uniform(v, v->mesh_prog, "u_anchor");
    v->u_mvp = gl_uniform(v, v->mesh_prog, "u_mvp");
    v->u_right = gl_uniform(v, v->mesh_prog, "u_right");
    v->u_up = gl_uniform(v, v->mesh_prog, "u_up");
    v->u_fwd = gl_uniform(v, v->mesh_prog, "u_fwd");
    v->u_lamp = gl_uniform(v, v->mesh_prog, "u_lamp");
    v->u_wire = gl_uniform(v, v->mesh_prog, "u_wire");
    v->u_hide_back = gl_uniform(v, v->mesh_prog, "u_hide_back");
    v->u_tex = gl_uniform(v, v->tex_prog, "u_tex");
    if (v->u_anchor < 0 || v->u_mvp < 0 || v->u_right < 0 || v->u_up < 0 || v->u_fwd < 0 ||
        v->u_lamp < 0 || v->u_wire < 0 || v->u_hide_back < 0 || v->u_tex < 0) {
        fail_view(v);
        return NULL;
    }
    v->gl.UseProgram(v->mesh_prog);
    v->gl.Uniform1i(v->u_wire, 0);
    v->gl.Uniform1i(v->u_hide_back, 0);
    v->gl.UseProgram(v->tex_prog);
    v->gl.Uniform1i(v->u_tex, 0);
    if (!es) {
        v->gl.Enable(GL_PROGRAM_POINT_SIZE);
        v->gl.GenVertexArrays(1, &v->vao);
        v->gl.BindVertexArray(v->vao);
    }
    v->gl.GenBuffers(1, &v->blit_vbo);
    v->gl.PixelStorei(GL_UNPACK_ALIGNMENT, 1);
    v->gl.PixelStorei(GL_PACK_ALIGNMENT, 1);
    v->gl.Disable(GL_DITHER);
    v->gl.FrontFace(GL_CCW);
    v->gl.DepthFunc(GL_LEQUAL);
    if (gl_ok(v, "context setup") != 0) {
        fail_view(v);
        return NULL;
    }
    SDL_GetWindowSize(window, &min_w, &min_h);
    if (min_w > 64) {
        min_w = 64;
    }
    if (min_h > 48) {
        min_h = 48;
    }
    if (owns_window) SDL_SetWindowMinimumSize(window, min_w, min_h);
    SDL_GL_SetSwapInterval(1);
    return v;
}

static GlView *try_open(int es, int hidden, const char *title, int width,
                        int height, char *err, size_t err_n)
{
    SDL_WindowFlags flags = SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE;
    SDL_Window *window;
    SDL_GLContext ctx;
    GlView *view;
    snprintf(err, err_n, "failed");
    set_attrs(es);
    if (hidden) {
        flags |= SDL_WINDOW_HIDDEN;
    }
    window = SDL_CreateWindow(title, width, height, flags);
    if (!window) {
        snprintf(err, err_n, "%s", SDL_GetError());
        return NULL;
    }
    ctx = SDL_GL_CreateContext(window);
    if (!ctx) {
        snprintf(err, err_n, "%s", SDL_GetError());
        SDL_DestroyWindow(window);
        return NULL;
    }
    view = finish_view(window, ctx, es, true);
    if (!view) {
        snprintf(err, err_n, "%s", SDL_GetError());
        return NULL;
    }
    return view;
}

GlView *gl_view_open(const char *title, int width, int height, int hidden)
{
    char es_err[256];
    char gl_err[256];
    int pass;
    int passes = hidden ? 2 : 1;
    snprintf(es_err, sizeof es_err, "not tried");
    snprintf(gl_err, sizeof gl_err, "not tried");
    for (pass = 0; pass < passes; ++pass) {
        int hide = hidden && pass == 0;
        GlView *view = try_open(1, hide, title, width, height, es_err, sizeof es_err);
        if (view) {
            return view;
        }
        view = try_open(0, hide, title, width, height, gl_err, sizeof gl_err);
        if (view) {
            return view;
        }
    }
    SDL_GL_ResetAttributes();
    SDL_SetError("GLES2 (%s); OpenGL 3.3 (%s)", es_err, gl_err);
    return NULL;
}

static void free_meshes(GlView *view)
{
    for (int i = 0; i < view->nmeshes; ++i) {
        view->gl.DeleteBuffers(1, &view->meshes[i].vbo);
    }
    free(view->meshes);
    view->meshes = NULL;
    view->nmeshes = 0;
    view->uploaded = 0;
}

void gl_view_destroy(GlView *view)
{
    if (!view) {
        return;
    }
    if (view->ctx && view->window) {
        SDL_GL_MakeCurrent(view->window, view->ctx);
    }
    if (view->gl.DeleteProgram) {
        if (view->mesh_prog) {
            view->gl.DeleteProgram(view->mesh_prog);
        }
        if (view->tex_prog) {
            view->gl.DeleteProgram(view->tex_prog);
        }
    }
    free_meshes(view);
    if (view->scene_prog) view->gl.DeleteProgram(view->scene_prog);
    if (view->flight_prog) view->gl.DeleteProgram(view->flight_prog);
    if (view->rgb_prog) view->gl.DeleteProgram(view->rgb_prog);
    scene_gl_close(view);
    hud_gl_close(view);
    cockpit_gl_close(view);
    tv_gl_close(view);
    if (view->flight_tex[0]) view->gl.DeleteTextures(3, view->flight_tex);
    if (view->stream.vbo) view->gl.DeleteBuffers(1, &view->stream.vbo);
    mesh_free(&view->frame);
    if (view->blit_vbo) {
        view->gl.DeleteBuffers(1, &view->blit_vbo);
    }
    if (view->gl.DeleteTextures) {
        unsigned textures[5];
        int n = 0;
        if (view->color) {
            textures[n++] = view->color;
        }
        if (view->hud_tex) {
            textures[n++] = view->hud_tex;
        }
        for (int i = 0; i < 3; ++i)
            if (view->overlay_tex[i]) textures[n++] = view->overlay_tex[i];
        if (n) {
            view->gl.DeleteTextures(n, textures);
        }
    }
    if (view->depth && view->gl.DeleteRenderbuffers) {
        view->gl.DeleteRenderbuffers(1, &view->depth);
    }
    if (view->smooth_fbo) {
        view->gl.DeleteRenderbuffers(1, &view->smooth_colour);
        view->gl.DeleteRenderbuffers(1, &view->smooth_depth);
        view->gl.DeleteFramebuffers(1, &view->smooth_fbo);
    }
    if (view->fbo && view->gl.DeleteFramebuffers) {
        view->gl.DeleteFramebuffers(1, &view->fbo);
    }
    if (view->vao && view->gl.DeleteVertexArrays) {
        view->gl.DeleteVertexArrays(1, &view->vao);
    }
    if (view->ctx) {
        SDL_GL_DestroyContext(view->ctx);
    }
    if (view->owns_window) {
        SDL_DestroyWindow(view->window);
    }
    free(view);
}

SDL_Window *gl_view_window(const GlView *view)
{
    return view->window;
}

SDL_GLContext gl_view_context(const GlView *view)
{
    return view->ctx;
}

const char *gl_view_name(const GlView *view)
{
    return view->name;
}

const char *gl_view_detail(const GlView *view)
{
    return view->detail;
}

int gl_view_begin(GlView *view, const Scene *scene, int epoch, int width, int height,
                  Vec3 lamp, bool cull, bool wire)
{
    if (width <= 0 || height <= 0) {
        SDL_SetError("bad viewport");
        return -1;
    }
    if (!SDL_GL_MakeCurrent(view->window, view->ctx)) {
        return -1;
    }
    gl_bind_vao(view);
    if (view->uploaded != epoch) {
        free_meshes(view);
        view->meshes = calloc((size_t)scene->nmeshes, sizeof(GlMesh));
        if (!view->meshes) {
            SDL_SetError("out of memory");
            return -1;
        }
        view->nmeshes = scene->nmeshes;
        for (int i = 0; i < scene->nmeshes; ++i) {
            if (upload_mesh(view, &view->meshes[i], &scene->meshes[i], false) != 0) {
                return -1;
            }
        }
        view->uploaded = epoch;
    }
    if (ensure_fbo(view, width, height) != 0) {
        return -1;
    }
    view->gl.BindFramebuffer(GL_FRAMEBUFFER, view->fbo);
    view->gl.Viewport(0, 0, width, height);
    view->gl.Disable(GL_BLEND);
    view->gl.Enable(GL_DEPTH_TEST);
    view->gl.ClearColor(28.0f / 255.0f, 34.0f / 255.0f, 42.0f / 255.0f, 1.0f);
    view->gl.Clear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    view->gl.UseProgram(view->mesh_prog);
    view->gl.Uniform3f(view->u_lamp, lamp.x, lamp.y, lamp.z);
    view->gl.Uniform1f(view->u_anchor, 0);
    view->gl.Uniform1i(view->u_wire, wire ? 1 : 0);
    view->gl.Uniform1i(view->u_hide_back, cull);
    return gl_ok(view, "frame setup");
}

/* Record the nearest depth once. Allow a small rasterization tolerance
   when painting that surface in source order. The colour pass cannot
   accumulate bias or push the stored depth through foreground objects. */
void gl_view_pass(GlView *view, DrawPass pass)
{
    unsigned char colour = pass != PASS_DEPTH;
    view->gl.ColorMask(colour, colour, colour, colour);
    view->gl.DepthMask(pass != PASS_COLOUR);
    if (pass == PASS_DEPTH) {
        view->gl.Enable(GL_POLYGON_OFFSET_FILL);
        view->gl.PolygonOffset(DEPTH_SLOPE_FACTOR, 2.0f);
    } else {
        view->gl.Disable(GL_POLYGON_OFFSET_FILL);
    }
}

void gl_view_instance(GlView *view, int mesh, const float mvp[16],
                      Vec3 right, Vec3 up, Vec3 forward, DrawPass pass, bool grounded)
{
    const GlMesh *gpu = &view->meshes[mesh];
    view->gl.UniformMatrix4fv(view->u_mvp, 1, 0, mvp);
    view->gl.Uniform3f(view->u_right, right.x, right.y, right.z);
    view->gl.Uniform3f(view->u_up, up.x, up.y, up.z);
    view->gl.Uniform3f(view->u_fwd, forward.x, forward.y, forward.z);
    bind_mesh_attribs(view, gpu->vbo);
    int n = gpu->triangle_verts;
    if (pass == PASS_POINTS) {
        view->gl.Uniform1f(view->u_anchor, grounded ? 1.0f / view->fbo_h : 0);
        view->gl.DrawArrays(GL_POINTS, n * 3, gpu->point_count);
    } else if (pass == PASS_WIRE) {
        view->gl.DrawArrays(GL_LINES, n, n * 2);
    } else {
        view->gl.DrawArrays(GL_TRIANGLES, 0, n);
    }
}

int gl_view_end(GlView *view)
{
    return gl_ok(view, "draw");
}

int gl_view_read(const GlView *view, unsigned char *pix, int width, int height)
{
    GlView *v = (GlView *)view;
    unsigned char *rgba;
    int y;
    if (v->fbo_w != width || v->fbo_h != height) {
        SDL_SetError("snapshot size does not match the framebuffer");
        return -1;
    }
    if (!SDL_GL_MakeCurrent(v->window, v->ctx)) {
        return -1;
    }
    rgba = malloc((size_t)width * (size_t)height * 4u);
    if (!rgba) {
        SDL_SetError("out of memory");
        return -1;
    }
    v->gl.BindFramebuffer(GL_FRAMEBUFFER, v->fbo);
    v->gl.ReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    if (gl_ok(v, "read") != 0) {
        free(rgba);
        return -1;
    }
    for (y = 0; y < height; ++y) {
        const unsigned char *src = rgba + (size_t)(height - 1 - y) * (size_t)width * 4u;
        unsigned char *dst = pix + (size_t)y * (size_t)width * 3u;
        int x;
        for (x = 0; x < width; ++x) {
            dst[x * 3] = src[x * 4];
            dst[x * 3 + 1] = src[x * 4 + 1];
            dst[x * 3 + 2] = src[x * 4 + 2];
        }
    }
    free(rgba);
    return 0;
}

int gl_view_present(GlView *view, const char *status, const char *help)
{
    int win_w = 0;
    int win_h = 0;
    int hud;
    if (!SDL_GetWindowSizeInPixels(view->window, &win_w, &win_h) ||
        win_w <= 0 || win_h <= 0) {
        SDL_SetError("window has no pixels");
        return -1;
    }
    if (!SDL_GL_MakeCurrent(view->window, view->ctx)) {
        return -1;
    }
    gl_bind_vao(view);
    view->gl.BindFramebuffer(GL_FRAMEBUFFER, 0);
    view->gl.Viewport(0, 0, win_w, win_h);
    view->gl.Disable(GL_DEPTH_TEST);
    view->gl.Disable(GL_CULL_FACE);
    view->gl.Disable(GL_BLEND);
    view->gl.ClearColor(28.0f / 255.0f, 34.0f / 255.0f, 42.0f / 255.0f, 1.0f);
    view->gl.Clear(GL_COLOR_BUFFER_BIT);
    view->gl.UseProgram(view->tex_prog);
    view->gl.ActiveTexture(GL_TEXTURE0);
    view->gl.BindTexture(GL_TEXTURE_2D, view->color);
    draw_quad(view, -1.0f, -1.0f, 1.0f, 1.0f, 0.0f, 0.0f, 1.0f, 1.0f);
    hud = upload_hud(view, status, help, win_w);
    if (hud < 0) {
        return -1;
    }
    if (hud > 0) {
        float y_bottom = 1.0f - (30.0f / (float)win_h) * 2.0f;
        view->gl.Enable(GL_BLEND);
        view->gl.BlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        view->gl.BindTexture(GL_TEXTURE_2D, view->hud_tex);
        draw_quad(view, -1.0f, y_bottom, 1.0f, 1.0f, 0.0f, 0.0f, 1.0f, 1.0f);
    }
    if (!SDL_GL_SwapWindow(view->window)) {
        return -1;
    }
    return gl_ok(view, "present");
}

/* The flight mesh uses the three colour channels for palette index,
 * span priority and world units per camera unit (zero for screen
 * polygons, negative for the ground backdrop). Keep the original depth
 * for projection and near clipping. For the backdrop, intersect the
 * eye ray with sea level by dividing by its drop in camera heights. The
 * painter's layers determine visibility, including coplanar decals. */
static const char *SCENE_VS =
    "#version 330 core\n"
    "layout(location=0) in vec3 a_pos;\n"
    "layout(location=2) in vec3 a_face;\n"
    "uniform vec3 origin, focal, scale, ground;\n"
    "uniform bool eye, flip;\n"
    "uniform sampler2D palette;\n"
    "flat out vec4 face;\n"
    "out vec4 eye_position;\n"
    "void main() {\n"
    "  eye_position = a_face.z < 0.0 ? vec4(a_pos, dot(a_pos, ground))\n"
    "                                : vec4(a_pos * a_face.z, 1.0);\n"
    "  vec2 xy = a_pos.xy;\n"
    "  float w = 1.0, z = 0.0;\n"
    "  if (a_face.z != 0.0) {\n"
    "    w = a_pos.z;\n"
    "    z = w - 2.0 * focal.z;\n"
    "    xy = xy * focal.xy + origin.xy * w;\n"
    "  }\n"
    "  gl_Position = vec4(xy * scale.xy + vec2(-w, w), z, w);\n"
    "  if (flip) gl_Position.y = -gl_Position.y;\n"
    "  if (eye) {\n"
    "    int index = int(round(a_face.x * 255.0));\n"
    "    face = vec4(texelFetch(palette, ivec2(index, 0), 0).rgb, a_face.y);\n"
    "  } else {\n"
    "    face = vec4(a_face.x, 1.0, 0.0, a_face.y);\n"
    "  }\n"
    "}\n";

#define AERIAL_PERSPECTIVE \
    "uniform sampler2D palette;\n" \
    "uniform int sky;\n" \
    "uniform float daylight;\n" \
    "vec3 aerial_perspective(vec3 colour, float haze, int glass) {\n" \
    "  vec3 air = sky < 0 ? vec3(0.50, 0.70, 0.92) * daylight\n" \
    "                     : texelFetch(palette, ivec2(sky | glass, 0), 0).rgb;\n" \
    "  return mix(colour, air, haze);\n" \
    "}\n"

static const char *SCENE_FS =
    "#version 330 core\n"
    "flat in vec4 face;\n"
    "in vec4 eye_position;\n"
    "uniform bool eye;\n"
    "out vec4 frag_color;\n"
    AERIAL_PERSPECTIVE
    "void main() {\n"
    "  float radius = length(eye_position.xyz) / max(eye_position.w, 1e-6);\n"
    "  float range = max(radius - 12000.0, 0.0);\n"
    "  float haze = 0.78 * (1.0 - exp2(-range / 190000.0));\n"
    "  vec3 colour = eye ? aerial_perspective(face.rgb, haze, 0) : vec3(face.rg, haze);\n"
    "  frag_color = vec4(colour, 1.0);\n"
    "  gl_FragDepth = face.a;\n"
    "}\n";

/* The mesh pass stores index in R, coverage in G and haze in B. Apply the
 * glass bit to the newly rasterized index before looking up the colour.
 * Preserve the indexed frame wherever the sim painted 2D artwork. */
static const char *FLIGHT_FS =
    "#version 330 core\n"
    "in vec2 v_uv;\n"
    "out vec4 frag_color;\n"
    "uniform sampler2D world, picture, mask;\n"
    "uniform int tint;\n"
    AERIAL_PERSPECTIVE
    "void main() {\n"
    "  vec2 p = vec2(v_uv.x, 1.0 - v_uv.y);\n"
    "  vec3 scene = texture(world, v_uv).rgb;\n"
    "  float haze = 0.0;\n"
    "  int layer = int(round(texture(mask, p).r * 255.0));\n"
    "  int glass = layer == 2 ? tint : 0;\n"
    "  int index = int(round(texture(picture, p).r * 255.0));\n"
    "  if (scene.g > 0.5 && (layer == 0 || layer == 2)) {\n"
    "    index = int(round(scene.r * 255.0)) | glass;\n"
    "    haze = scene.b;\n"
    "  }\n"
    "  vec3 colour = texelFetch(palette, ivec2(index, 0), 0).rgb;\n"
    "  frag_color = vec4(aerial_perspective(colour, haze, glass), 1.0);\n"
    "}\n";

/* The same for a world in RGB, with coverage in alpha. */
static const char *RGB_FS =
    "#version 330 core\n"
    "in vec2 v_uv;\n"
    "out vec4 frag_color;\n"
    "uniform sampler2D world, picture, mask, palette;\n"
    "uniform mat4 glass, glass_glow, glass_lamp;\n"
    "void main() {\n"
    "  vec2 p = vec2(v_uv.x, 1.0 - v_uv.y);\n"
    "  vec4 scene = texture(world, v_uv);\n"
    "  int layer = int(round(texture(mask, p).r * 255.0));\n"
    "  int index = int(round(texture(picture, p).r * 255.0));\n"
    "  vec3 colour = texelFetch(palette, ivec2(index, 0), 0).rgb;\n"
    "  if (scene.a > 0.25 && layer == 0) colour = scene.rgb;\n"
    "  float glow = clamp(4.0 - 4.0 * scene.a, 0.0, 1.0);\n"
    "  float lamp = clamp(3.0 - 4.0 * scene.a, 0.0, 1.0);\n"
    "  vec4 c = vec4(scene.rgb, 1.0);\n"
    "  if (scene.a > 0.25 && layer == 2)\n"
    "    colour = mix(mix(glass * c, glass_glow * c, glow), glass_lamp * c, lamp).rgb;\n"
    "  frag_color = vec4(colour, 1.0);\n"
    "}\n";

/* VR uses the compatibility pipeline for spans and late composition. */
static void flight_end(GlView *v)
{
    v->gl.UseProgram(0);
    v->gl.BindVertexArray(0);
    v->gl.BindBuffer(GL_ARRAY_BUFFER, 0);
    v->gl.ActiveTexture(GL_TEXTURE0);
}

GlView *gl_flight_open(SDL_Window *window, bool compatibility)
{
    static const char *attrib[] = {"a_pos", "a_uv"};
    static const char *samplers[] = {"world", "picture", "mask", "palette"};
    set_attrs(0);
    if (compatibility)
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_COMPATIBILITY);
    SDL_GLContext ctx = SDL_GL_CreateContext(window);
    SDL_GL_ResetAttributes();
    if (!ctx) return NULL;
    GlView *v = finish_view(window, ctx, 0, false);
    if (!v) return NULL;
    if (gl_link(v, SCENE_VS, SCENE_FS, NULL, 0, &v->scene_prog) != 0 ||
        gl_link(v, TEX_VS_GL, FLIGHT_FS, attrib, 2, &v->flight_prog) != 0 ||
        gl_link(v, TEX_VS_GL, RGB_FS, attrib, 2, &v->rgb_prog) != 0 ||
        scene_gl_open(v) != 0 || hud_gl_open(v) != 0 || cockpit_gl_open(v) != 0 ||
        tv_gl_open(v) != 0) {
        fail_view(v);
        return NULL;
    }
    v->gl.UseProgram(v->scene_prog);
    v->gl.Uniform1i(gl_uniform(v, v->scene_prog, "palette"), 3);
    v->u_eye = gl_uniform(v, v->scene_prog, "eye");
    v->u_flip = gl_uniform(v, v->scene_prog, "flip");
    v->u_eye_light = gl_uniform(v, v->scene_prog, "daylight");
    v->u_eye_sky = gl_uniform(v, v->scene_prog, "sky");
    v->u_ground = gl_uniform(v, v->scene_prog, "ground");
    v->u_origin = gl_uniform(v, v->scene_prog, "origin");
    v->u_focal = gl_uniform(v, v->scene_prog, "focal");
    v->u_scale = gl_uniform(v, v->scene_prog, "scale");
    v->gl.UseProgram(v->flight_prog);
    for (int i = 0; i < 4; ++i)
        v->gl.Uniform1i(gl_uniform(v, v->flight_prog, samplers[i]), i);
    v->gl.UseProgram(v->rgb_prog);
    for (int i = 0; i < 4; ++i)
        v->gl.Uniform1i(gl_uniform(v, v->rgb_prog, samplers[i]), i);
    v->u_rgb_glass[SCENE_PLAIN] = gl_uniform(v, v->rgb_prog, "glass");
    v->u_rgb_glass[SCENE_GLOWING] = gl_uniform(v, v->rgb_prog, "glass_glow");
    v->u_rgb_glass[SCENE_SHINING] = gl_uniform(v, v->rgb_prog, "glass_lamp");
    v->u_tint = gl_uniform(v, v->flight_prog, "tint");
    v->u_flight_light = gl_uniform(v, v->flight_prog, "daylight");
    v->u_flight_sky = gl_uniform(v, v->flight_prog, "sky");
    v->gl.GenTextures(3, v->flight_tex);
    flight_end(v);
    if (gl_ok(v, "flight setup") != 0) {
        fail_view(v);
        return NULL;
    }
    return v;
}

/* Only polygons with a priority of at least LOW and below HIGH. */
static int flight_mesh(GlView *v, GlMesh *gpu, int width, int height, const uint32_t *words,
                       unsigned count)
{
    Mesh *mesh = &v->frame;
    mesh->nverts = mesh->ntris = 0;
    v->sky_index = -1;
    if (count <= LIVE_PROJECTION || count > LIVE_WORDS ||
        (int16_t)words[2] <= 0 || (words[2] >> 16) > 256) {
        SDL_SetError("bad live projection");
        return -1;
    }
    for (unsigned i = LIVE_PROJECTION; i < count;) {
        uint32_t marker = words[i];
        bool camera = marker == LIVE_GROUND || (marker & 0xffff) == 0;
        if (camera) ++i;
        uint32_t header = i < count ? words[i++] : 0;
        float scale = 0.0f;
        if (marker == LIVE_GROUND) {
            if (count - i < LIVE_GROUND_WORDS) {
                SDL_SetError("missing live ground plane");
                return -1;
            }
            float altitude = fmaxf(1.0f, (int32_t)words[i]);
            float down = -1.0f / (16384.0f * altitude);
            v->ground = (Vec3){down * (int16_t)words[i + 1],
                               down * (int16_t)(words[i + 1] >> 16),
                               down * (int16_t)words[i + 2]};
            scale = -1.0f;
            i += LIVE_GROUND_WORDS;
        } else if (camera) {
            int exponent = (int16_t)(marker >> 16);
            if (exponent < -31 || exponent > 31) {
                SDL_SetError("bad live camera scale");
                return -1;
            }
            scale = ldexpf(1.0f, exponent);
        }
        unsigned n = header & 255;
        /* The span resolver chooses the greatest signed priority. */
        float depth = (32767 - (int16_t)(header >> 16)) / 65535.0f;
        Rgb index = {((header >> 8) & 255) / 255.0f, depth, scale};
        Vec3 corners[LIVE_CORNERS];
        if (!camera && n == LIVE_SKY) {
            /* Twilight and night replace the daytime sky mesh with one
             * flat colour. Its palette entry already includes lighting. */
            v->sky_index = (header >> 8) & 255;
            n = 4;
            corners[0] = (Vec3){0, 0, 0};
            corners[1] = (Vec3){width, 0, 0};
            corners[2] = (Vec3){width, height, 0};
            corners[3] = (Vec3){0, height, 0};
        } else if (n < 3 || n > LIVE_CORNERS || n * (camera ? 3 : 1) > count - i) {
            SDL_SetError("bad live polygon size");
            return -1;
        } else if (camera) {
            for (unsigned k = 0; k < n; ++k) {
                corners[k] = (Vec3){(int32_t)words[i], (int32_t)words[i + 1],
                                    (int32_t)words[i + 2]};
                i += 3;
            }
        } else {
            /* Match the span filler's floor-x, ceil-y sampling. */
            for (unsigned k = 0; k < n; ++k) {
                uint32_t point = words[i++];
                corners[k] = (Vec3){(int16_t)point * 0.25f - 0.5f,
                                    (int16_t)(point >> 16) * 0.25f + 0.5f, 0};
            }
        }
        if (mesh_append_face(mesh, &v->vcap, &v->tcap, corners, (int)n, index) != 0) {
            SDL_SetError("could not triangulate flight scene");
            return -1;
        }
    }
    gpu->triangle_verts = 0;
    return upload_mesh(v, gpu, mesh, true);
}

static int flight_snapshot(GlView *v, const char *path, int w, int h)
{
    SDL_Surface *surface = SDL_CreateSurface(w, h, SDL_PIXELFORMAT_RGBA32);
    if (!surface) return -1;
    v->gl.ReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, surface->pixels);
    bool ok = gl_ok(v, "flight readback") == 0 &&
              SDL_FlipSurface(surface, SDL_FLIP_VERTICAL) && SDL_SaveBMP(surface, path);
    SDL_DestroySurface(surface);
    return ok ? 0 : -1;
}

int gl_flight_save(GlView *v, const char *path)
{
    int w, h;
    if (!SDL_GetWindowSizeInPixels(v->window, &w, &h)) return -1;
    v->gl.BindFramebuffer(GL_FRAMEBUFFER, 0);
    return flight_snapshot(v, path, w, h);
}

static float flight_daylight(const uint32_t *words)
{
    return 1.0f - (words[2] >> 16) / 256.0f;
}

/* The desktop needs indices until the HUD glass pass. VR composites
 * the panel later and needs RGB with row zero at the texture bottom. */
static void flight_scene(GlView *v, const GlMesh *gpu, int width, int height,
                         const unsigned char *palette, const uint32_t *words, bool eye, bool flip)
{
    v->gl.ActiveTexture(GL_TEXTURE0 + 3);
    v->gl.BindTexture(GL_TEXTURE_2D, v->flight_tex[2]);
    tex_params(v);
    v->gl.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 256, 1, 0, GL_RGBA,
                     GL_UNSIGNED_BYTE, palette);
    v->gl.ActiveTexture(GL_TEXTURE0);
    v->gl.Enable(GL_DEPTH_TEST);
    v->gl.UseProgram(v->scene_prog);
    v->gl.Uniform1i(v->u_flip, flip);
    v->gl.Uniform1i(v->u_eye, eye);
    v->gl.Uniform3f(v->u_ground, v->ground.x, v->ground.y, v->ground.z);
    if (eye) {
        v->gl.Uniform1f(v->u_eye_light, flight_daylight(words));
        v->gl.Uniform1i(v->u_eye_sky, v->sky_index);
    }
    float near_z = (uint16_t)words[2];
    v->gl.Uniform3f(v->u_origin, -(int16_t)words[0] * 0.25f - 0.5f,
                   -(int16_t)(words[0] >> 16) * 0.25f + 0.5f, 0);
    v->gl.Uniform3f(v->u_focal, (int16_t)words[1] * near_z * 0.25f,
                   (int16_t)(words[1] >> 16) * near_z * 0.25f, near_z);
    v->gl.Uniform3f(v->u_scale, 2.0f / width, -2.0f / height, 0);
    if (gpu->triangle_verts) {
        bind_mesh_attribs(v, gpu->vbo);
        v->gl.DrawArrays(GL_TRIANGLES, 0, gpu->triangle_verts);
    }
    v->gl.Disable(GL_DEPTH_TEST);
}

/* The colour that distant things fade to, as in the shader. */
static void flight_air(GlView *v, const unsigned char *palette, const uint32_t *words)
{
    float day = flight_daylight(words);
    v->air = (Vec3){0.50f * day, 0.70f * day, 0.92f * day};
    if (v->sky_index >= 0) {
        const unsigned char *c = palette + 4 * v->sky_index;
        v->air = (Vec3){c[0] / 255.0f, c[1] / 255.0f, c[2] / 255.0f};
    }
}

int gl_flight_eye(GlView *v, int width, int height, const unsigned char *palette,
                  const uint32_t *words, unsigned count)
{
    if (flight_mesh(v, &v->stream, width, height, words, count) != 0)
        return -1;
    flight_air(v, palette, words);
    v->gl.Viewport(0, 0, width, height);
    v->gl.ClearColor(0, 0, 0, 1);
    v->gl.Clear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    flight_scene(v, &v->stream, width, height, palette, words, true, true);
    flight_end(v);
    return gl_ok(v, "flight eye");
}

void gl_flight_scene_now(GlView *v)
{
    scene_gl_time(v, SDL_GetTicksNS() / 1e6);
}

int gl_flight_scene_eye(GlView *v, int width, const GlEye *eye)
{
    gl_bind_vao(v);
    int result = scene_gl_draw_eye(v, width, eye);
    flight_end(v);
    return result;
}

bool gl_flight_tv(GlView *v, unsigned *texture, float place[4], float *corner)
{
    gl_bind_vao(v);
    tv_gl_update(v);
    flight_end(v);
    *texture = tv_gl_texture(v);
    return tv_gl_place(v, place, corner);
}

void gl_flight_panel(GlView *v, const GlPanel *panel)
{
    if (panel->window) SDL_GL_MakeCurrent(v->window, v->ctx);
    cockpit_gl_panel(v, panel);
    v->gl.BindBuffer(GL_ARRAY_BUFFER, 0);
}

void gl_flight_cockpit(GlView *v, bool on)
{
    v->cockpit_on = on;
}

bool gl_flight_has_cockpit(const GlView *v)
{
    return v->cockpit_on && cockpit_gl_ready(v, false);
}

void gl_flight_window_cockpit(GlView *v, bool on)
{
    v->window_cockpit = on;
}

void gl_flight_shadows(GlView *v, bool on)
{
    v->shadows = on;
}

void gl_flight_hud_eye(GlView *v, const float matrix[16], const float glass[3],
                       const unsigned char *palette)
{
    gl_bind_vao(v);
    hud_gl_draw_eye(v, matrix, glass, palette);
    flight_end(v);
}

void gl_flight_overlay(GlView *v, const GlOverlay *overlays, int count)
{
    v->noverlays = SDL_min(count, (int)SDL_arraysize(v->overlays));
    for (int i = 0; i < v->noverlays; ++i) v->overlays[i] = overlays[i];
}

void gl_flight_capture(GlView *v, void (*done)(const uint32_t *pixels, int width, int height))
{
    v->capture = done;
}

static void capture(GlView *v)
{
    int w, h;
    void (*done)(const uint32_t *, int, int) = v->capture;
    v->capture = NULL;
    if (!SDL_GetWindowSizeInPixels(v->window, &w, &h)) return;
    SDL_Surface *surface = SDL_CreateSurface(w, h, SDL_PIXELFORMAT_RGBA32);
    if (!surface) return;
    v->gl.BindFramebuffer(GL_FRAMEBUFFER, 0);
    v->gl.ReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, surface->pixels);
    if (gl_ok(v, "flight readback") == 0 && SDL_FlipSurface(surface, SDL_FLIP_VERTICAL))
        done(surface->pixels, w, h);
    SDL_DestroySurface(surface);
}

void gl_flight_draw_overlay(GlView *v)
{
    int w, h;
    if (v->capture) capture(v);
    if (!v->noverlays || !SDL_GetWindowSizeInPixels(v->window, &w, &h)) return;
    gl_bind_vao(v);
    v->gl.BindFramebuffer(GL_FRAMEBUFFER, 0);
    v->gl.Viewport(0, 0, w, h);
    v->gl.UseProgram(v->tex_prog);
    v->gl.Enable(GL_BLEND);
    v->gl.BlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    v->gl.ActiveTexture(GL_TEXTURE0);
    for (int i = 0; i < v->noverlays; ++i) {
        const GlOverlay *o = &v->overlays[i];
        float x = o->dest.x / w * 2 - 1, y = 1 - o->dest.y / h * 2;
        if (!v->overlay_tex[i]) v->gl.GenTextures(1, &v->overlay_tex[i]);
        v->gl.BindTexture(GL_TEXTURE_2D, v->overlay_tex[i]);
        if (v->overlay_revision[i] != o->revision) {
            tex_params(v);
            v->gl.TexImage2D(GL_TEXTURE_2D, 0, v->internal_rgba, o->width, o->height, 0, GL_RGBA,
                             GL_UNSIGNED_BYTE, o->pixels);
            /* Hardly ever the size of the window: text needs all its pixels. */
            if (v->gl.GenerateMipmap) v->gl.GenerateMipmap(GL_TEXTURE_2D);
            v->gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER,
                                v->gl.GenerateMipmap ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
            v->gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            v->overlay_revision[i] = o->revision;
        }
        draw_quad(v, x, y, x + o->dest.w / w * 2, y - o->dest.h / h * 2, 0, 0, 1, 1);
    }
    v->gl.Disable(GL_BLEND);
    flight_end(v);
}

int gl_flight_scene(GlView *v, const uint32_t *words, unsigned count)
{
    if (!SDL_GL_MakeCurrent(v->window, v->ctx)) return -1;
    int result = scene_gl_read(v, words, count);
    flight_end(v);
    return result;
}

void gl_flight_use_scene(GlView *v, bool on)
{
    v->scene_on = on;
}

bool gl_flight_has_scene(const GlView *v)
{
    return v->scene_on;
}

/* Over the game's panel, which has nothing there. */
static void draw_tv(GlView *v, float width, float height)
{
    float at[4], n;
    if (!tv_gl_place(v, at, &n)) return;
    const float w = at[2], h = at[3];
    const float corner[8][2] = {{n, 0}, {w - n, 0}, {w, n}, {0, n}, {0, h - n}, {w, h - n}, {w - n, h}, {n, h}};
    static const int order[18] = {0, 1, 2, 0, 2, 3, 3, 2, 5, 3, 5, 4, 4, 5, 6, 4, 6, 7};
    float data[18][4];
    for (int i = 0; i < 18; ++i) {
        const float *c = corner[order[i]];
        data[i][0] = 2 * (at[0] + c[0]) / width;
        data[i][1] = 1 - 2 * (at[1] + c[1]) / height;
        data[i][2] = c[0] / w;
        data[i][3] = 1 - c[1] / h;
    }
    v->gl.UseProgram(v->tex_prog);
    v->gl.ActiveTexture(GL_TEXTURE0);
    v->gl.BindTexture(GL_TEXTURE_2D, tv_gl_texture(v));
    v->gl.BindBuffer(GL_ARRAY_BUFFER, v->blit_vbo);
    v->gl.BufferData(GL_ARRAY_BUFFER, (ptrdiff_t)sizeof data, data, GL_STREAM_DRAW);
    for (unsigned i = 0; i < 6; ++i)
        (i < 2 ? v->gl.EnableVertexAttribArray : v->gl.DisableVertexAttribArray)(i);
    v->gl.VertexAttribPointer(0, 2, GL_FLOAT, 0, sizeof data[0], (const void *)0);
    v->gl.VertexAttribPointer(1, 2, GL_FLOAT, 0, sizeof data[0], (const void *)(2 * sizeof(float)));
    v->gl.DrawArrays(GL_TRIANGLES, 0, 18);
}

/* The game's picture and what belongs to which layer. ONLY_TEXTS: nothing but
 * what is drawn over the view. */
static bool use_layers(GlView *v, int width, int height, const unsigned char *pixels,
                       const unsigned char *mask, unsigned revision, bool only_texts)
{
    static const unsigned char nothing = LIVE_WORLD;
    const bool same = v->layers == revision && v->layers_texts == only_texts;
    unsigned char *texts = NULL;
    if (!pixels || !mask) {
        pixels = mask = &nothing;
        width = height = 1;
    } else if (only_texts && !same) {
        texts = malloc((size_t)width * (size_t)height);
        if (!texts) return false;
        for (int i = 0; i < width * height; ++i) texts[i] = mask[i] == LIVE_OVERLAY ? LIVE_OVERLAY : 0;
        mask = texts;
    }
    for (int i = 0; i < 2; ++i) {
        v->gl.ActiveTexture(GL_TEXTURE0 + 1 + i);
        v->gl.BindTexture(GL_TEXTURE_2D, v->flight_tex[i]);
        if (same) continue;
        tex_params(v);
        v->gl.TexImage2D(GL_TEXTURE_2D, 0, GL_R8, width, height, 0, GL_RED,
                         GL_UNSIGNED_BYTE, i == 0 ? pixels : mask);
    }
    free(texts);
    v->layers = revision;
    v->layers_texts = only_texts;
    return true;
}

int gl_flight_present(GlView *v, const SDL_FRect *dest, int width, int height,
                      const unsigned char *palette, const unsigned char *pixels,
                      const unsigned char *mask, unsigned revision, unsigned tint,
                      const uint32_t *words, unsigned count, const char *snapshot)
{
    int w, h;
    if (!SDL_GetWindowSizeInPixels(v->window, &w, &h) ||
        !SDL_GL_MakeCurrent(v->window, v->ctx)) return -1;
    int dw = (int)dest->w, dh = (int)dest->h;
    if (dw <= 0 || dh <= 0) return 0;
    gl_bind_vao(v);
    v->gl.ActiveTexture(GL_TEXTURE0);
    if (ensure_fbo(v, dw, dh) != 0) return -1;
    if (v->scene_on) tv_gl_update(v);
    v->gl.BindFramebuffer(GL_FRAMEBUFFER, v->fbo);
    /* Our cockpit is in the picture of the world. The game's layers over that
     * only have its texts then. */
    bool cockpit = v->scene_on && scene_gl_has_cockpit(v);
    bool smooth = cockpit && bind_smooth(v, dw, dh);
    v->gl.Viewport(0, 0, dw, dh);
    v->gl.ClearColor(0, 0, 0, 0);
    v->gl.Clear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    if (v->scene_on) {
        if (scene_gl_draw(v, width, height, words) != 0) return -1;
        if (smooth) resolve(v);
    } else {
        if (flight_mesh(v, &v->stream, width, height, words, count) != 0)
            return -1;
        flight_scene(v, &v->stream, width, height, palette, words, false, false);
    }

    v->gl.BindFramebuffer(GL_FRAMEBUFFER, 0);
    v->gl.Clear(GL_COLOR_BUFFER_BIT);
    v->gl.Viewport((int)dest->x, h - dh - (int)dest->y, dw, dh);
    if (v->scene_on) {
        float glass[16];
        v->gl.UseProgram(v->rgb_prog);
        for (int i = 0; i < 3; ++i) {
            scene_gl_glass(v, (enum scene_light)i, glass);
            v->gl.UniformMatrix4fv(v->u_rgb_glass[i], 1, 0, glass);
        }
    } else {
        v->gl.UseProgram(v->flight_prog);
        v->gl.Uniform1i(v->u_tint, (int)tint);
        v->gl.Uniform1f(v->u_flight_light, flight_daylight(words));
        v->gl.Uniform1i(v->u_flight_sky, v->sky_index);
    }
    v->gl.ActiveTexture(GL_TEXTURE0);
    v->gl.BindTexture(GL_TEXTURE_2D, v->color);
    if (!use_layers(v, width, height, pixels, mask, revision, cockpit)) return SDL_SetError("out of memory"), -1;
    draw_quad(v, -1, -1, 1, 1, 0, 0, 1, 1);
    if (v->scene_on && !cockpit) draw_tv(v, (float)width, (float)height);
    if (v->scene_on) hud_gl_draw(v, width, height, palette);
    flight_end(v);
    gl_flight_draw_overlay(v);
    if (gl_ok(v, "flight composite") != 0 ||
        (snapshot && flight_snapshot(v, snapshot, w, h) != 0)) return -1;
    return SDL_GL_SwapWindow(v->window) ? 0 : -1;
}
