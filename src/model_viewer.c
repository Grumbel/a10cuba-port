/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "db_mesh.h"
#include "model_gl.h"

#include <SDL3/SDL.h>

#include <ctype.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    char *name;
    Rgb kd;
} Material;

typedef struct {
    float yaw;
    float pitch;
    float distance;
    Vec3 target;
} Camera;

static Vec3 vec3(float x, float y, float z)
{
    Vec3 v = {x, y, z};
    return v;
}

static Vec3 vsub(Vec3 a, Vec3 b)
{
    return vec3(a.x - b.x, a.y - b.y, a.z - b.z);
}

static Vec3 vcross(Vec3 a, Vec3 b)
{
    return vec3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z,
                a.x * b.y - a.y * b.x);
}

static float vdot(Vec3 a, Vec3 b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

static Vec3 vnorm(Vec3 a)
{
    float len = sqrtf(vdot(a, a));
    if (len < 1e-8f) {
        return vec3(0, 0, 0);
    }
    return vec3(a.x / len, a.y / len, a.z / len);
}

static void *grow(void *ptr, int count, int *cap, size_t elem)
{
    if (count < *cap) {
        return ptr;
    }
    int next = *cap ? *cap * 2 : 64;
    while (next <= count) {
        next *= 2;
    }
    void *out = realloc(ptr, (size_t)next * elem);
    if (!out) {
        fprintf(stderr, "out of memory\n");
        exit(1);
    }
    *cap = next;
    return out;
}

static char *trim(char *s)
{
    while (*s && isspace((unsigned char)*s)) {
        ++s;
    }
    char *end = s + strlen(s);
    while (end > s && isspace((unsigned char)end[-1])) {
        *--end = '\0';
    }
    return s;
}

static void dir_name(const char *path, char *out, size_t out_len)
{
    const char *slash = strrchr(path, '/');
    if (!slash) {
        snprintf(out, out_len, ".");
        return;
    }
    size_t n = (size_t)(slash - path);
    if (n >= out_len) {
        n = out_len - 1;
    }
    memcpy(out, path, n);
    out[n] = '\0';
    if (n == 0) {
        snprintf(out, out_len, "/");
    }
}

static char *dup_text(const char *text)
{
    size_t n = strlen(text) + 1;
    char *out = malloc(n);
    if (!out) {
        fprintf(stderr, "out of memory\n");
        exit(1);
    }
    memcpy(out, text, n);
    return out;
}

static Material *find_mat(Material *mats, int nmats, const char *name)
{
    for (int i = 0; i < nmats; ++i) {
        if (strcmp(mats[i].name, name) == 0) {
            return &mats[i];
        }
    }
    return NULL;
}

static void free_mats(Material *mats, int nmats)
{
    for (int i = 0; i < nmats; ++i) {
        free(mats[i].name);
    }
    free(mats);
}

static void load_mtl(Material **mats, int *nmats, int *cap, const char *path)
{
    FILE *fp = fopen(path, "r");
    if (!fp) {
        fprintf(stderr, "cannot open material library %s\n", path);
        return;
    }
    char line[512];
    Material *cur = NULL;
    while (fgets(line, sizeof line, fp)) {
        char *s = trim(line);
        char *hash = strchr(s, '#');
        if (hash) {
            *hash = '\0';
            s = trim(s);
        }
        if (strncmp(s, "newmtl ", 7) == 0) {
            *mats = grow(*mats, *nmats, cap, sizeof(Material));
            cur = &(*mats)[(*nmats)++];
            cur->name = dup_text(s + 7);
            cur->kd = (Rgb){0.7f, 0.7f, 0.7f};
        } else if (cur && strncmp(s, "Kd ", 3) == 0) {
            sscanf(s + 3, "%f %f %f", &cur->kd.r, &cur->kd.g, &cur->kd.b);
        }
    }
    fclose(fp);
}

static int parse_index(const char *tok, int *vi, int *ni)
{
    *vi = 0;
    *ni = 0;
    if (sscanf(tok, "%d//%d", vi, ni) == 2) {
        return *vi > 0 ? 0 : -1;
    }
    int vt = 0;
    if (sscanf(tok, "%d/%d/%d", vi, &vt, ni) == 3) {
        return *vi > 0 ? 0 : -1;
    }
    if (sscanf(tok, "%d/%d", vi, &vt) >= 1 && *vi > 0) {
        *ni = 0;
        return 0;
    }
    if (sscanf(tok, "%d", vi) == 1 && *vi > 0) {
        return 0;
    }
    return -1;
}

static int load_obj(Mesh *mesh, const char *path)
{
    memset(mesh, 0, sizeof *mesh);
    FILE *fp = fopen(path, "r");
    if (!fp) {
        fprintf(stderr, "cannot open %s\n", path);
        return -1;
    }
    int vcap = 0, ncap = 0, tcap = 0;
    Vec3 *norms = NULL;
    int nnorms = 0;
    Material *mats = NULL;
    int nmats = 0, mcap = 0;
    int rc = -1;
    Rgb color = {0.75f, 0.75f, 0.75f};
    char line[1024];
    char directory[1024];
    dir_name(path, directory, sizeof directory);
    while (fgets(line, sizeof line, fp)) {
        char *s = trim(line);
        if (s[0] == '\0' || s[0] == '#') {
            continue;
        }
        if (strncmp(s, "v ", 2) == 0) {
            Vec3 v;
            if (sscanf(s + 2, "%f %f %f", &v.x, &v.y, &v.z) != 3) {
                goto done;
            }
            mesh->verts = grow(mesh->verts, mesh->nverts, &vcap, sizeof(Vec3));
            mesh->verts[mesh->nverts++] = v;
        } else if (strncmp(s, "vn ", 3) == 0) {
            Vec3 v;
            if (sscanf(s + 3, "%f %f %f", &v.x, &v.y, &v.z) != 3) {
                goto done;
            }
            norms = grow(norms, nnorms, &ncap, sizeof(Vec3));
            norms[nnorms++] = vnorm(v);
        } else if (strncmp(s, "mtllib ", 7) == 0) {
            const char *name = trim(s + 7);
            size_t dlen = strlen(directory);
            size_t nlen = strlen(name);
            char mtl[1024];
            if (dlen + 1 + nlen + 1 > sizeof mtl) {
                fprintf(stderr, "material path is too long\n");
                goto done;
            }
            memcpy(mtl, directory, dlen);
            mtl[dlen] = '/';
            memcpy(mtl + dlen + 1, name, nlen + 1);
            load_mtl(&mats, &nmats, &mcap, mtl);
        } else if (strncmp(s, "usemtl ", 7) == 0) {
            Material *mat = find_mat(mats, nmats, trim(s + 7));
            color = mat ? mat->kd : (Rgb){0.75f, 0.75f, 0.75f};
        } else if (strncmp(s, "f ", 2) == 0) {
            int idx[64], nidx[64], n = 0;
            char *tok = strtok(s + 2, " \t");
            while (tok && n < 64) {
                if (parse_index(tok, &idx[n], &nidx[n]) != 0) {
                    goto done;
                }
                if (idx[n] > mesh->nverts || (nidx[n] && nidx[n] > nnorms)) {
                    goto done;
                }
                ++n;
                tok = strtok(NULL, " \t");
            }
            if (n < 3) {
                continue;
            }
            Vec3 normal = vec3(0, 0, 0);
            bool lit = nidx[0] > 0;
            if (lit) {
                normal = norms[nidx[0] - 1];
            }
            for (int k = 1; k + 1 < n; ++k) {
                mesh->tris = grow(mesh->tris, mesh->ntris, &tcap, sizeof(Tri));
                Tri *tri = &mesh->tris[mesh->ntris++];
                tri->i0 = idx[0] - 1;
                tri->i1 = idx[k] - 1;
                tri->i2 = idx[k + 1] - 1;
                tri->normal = normal;
                tri->lit = lit;
                tri->two_sided = false;
                tri->color = color;
            }
        }
    }
    if (!mesh->nverts || !mesh->ntris) {
        fprintf(stderr, "%s has no triangles\n", path);
        goto done;
    }
    mesh_finish(mesh);
    rc = 0;
done:
    free(norms);
    free_mats(mats, nmats);
    fclose(fp);
    return rc;
}

static Camera camera_fit(const Mesh *mesh, int width, int height)
{
    float focal = 0.9f * (float)width;
    float span = 0.38f * (float)(width < height ? width : height);
    Camera cam;
    cam.yaw = 0.55f;
    cam.pitch = 0.28f;
    cam.distance = focal * mesh->radius / span;
    if (cam.distance < 0.5f) {
        cam.distance = 0.5f;
    }
    cam.target = mesh->center;
    return cam;
}

static void camera_basis(const Camera *cam, Vec3 *eye, Vec3 *right, Vec3 *up,
                         Vec3 *forward)
{
    float cp = cosf(cam->pitch);
    *eye = vec3(cam->target.x + cam->distance * cp * sinf(cam->yaw),
                cam->target.y + cam->distance * sinf(cam->pitch),
                cam->target.z + cam->distance * cp * cosf(cam->yaw));
    *forward = vnorm(vsub(cam->target, *eye));
    *right = vnorm(vcross(*forward, vec3(0, 1, 0)));
    if (right->x == 0 && right->y == 0 && right->z == 0) {
        *right = vec3(1, 0, 0);
    }
    *up = vcross(*right, *forward);
}

static Vec3 to_camera(Vec3 p, Vec3 eye, Vec3 right, Vec3 up, Vec3 forward)
{
    Vec3 d = vsub(p, eye);
    return vec3(vdot(d, right), vdot(d, up), vdot(d, forward));
}

static void shade(const Tri *tri, Vec3 right, Vec3 up, Vec3 forward,
                  unsigned char rgb[3])
{
    float light = 1.0f;
    if (tri->lit) {
        Vec3 n = vnorm(vec3(vdot(tri->normal, right), vdot(tri->normal, up),
                            vdot(tri->normal, forward)));
        Vec3 lamp = vnorm(vec3(0.35f, 0.75f, 0.45f));
        float nd = vdot(n, lamp);
        if (nd < 0) {
            nd = 0;
        }
        light = 0.32f + 0.68f * nd;
    }
    rgb[0] = (unsigned char)(fminf(tri->color.r * light, 1.0f) * 255.0f + 0.5f);
    rgb[1] = (unsigned char)(fminf(tri->color.g * light, 1.0f) * 255.0f + 0.5f);
    rgb[2] = (unsigned char)(fminf(tri->color.b * light, 1.0f) * 255.0f + 0.5f);
}

static void flat_color(const Tri *tri, unsigned char rgb[3])
{
    rgb[0] = (unsigned char)(fminf(tri->color.r, 1.0f) * 255.0f + 0.5f);
    rgb[1] = (unsigned char)(fminf(tri->color.g, 1.0f) * 255.0f + 0.5f);
    rgb[2] = (unsigned char)(fminf(tri->color.b, 1.0f) * 255.0f + 0.5f);
}

static void plot_px(unsigned char *pix, float *zbuf, int width, int height,
                    int x, int y, float iz, const unsigned char rgb[3])
{
    int at;
    if ((unsigned)x >= (unsigned)width || (unsigned)y >= (unsigned)height) {
        return;
    }
    at = y * width + x;
    if (iz <= zbuf[at]) {
        return;
    }
    zbuf[at] = iz;
    pix[at * 3] = rgb[0];
    pix[at * 3 + 1] = rgb[1];
    pix[at * 3 + 2] = rgb[2];
}

static void draw_edge(unsigned char *pix, float *zbuf, int width, int height,
                      float x0, float y0, float iz0, float x1, float y1, float iz1,
                      const unsigned char rgb[3])
{
    float dx = x1 - x0;
    float dy = y1 - y0;
    float span = fabsf(dx) > fabsf(dy) ? fabsf(dx) : fabsf(dy);
    int steps = (int)span;
    int i;
    if (steps < 1) {
        plot_px(pix, zbuf, width, height, (int)floorf(x0 + 0.5f),
                (int)floorf(y0 + 0.5f), iz0, rgb);
        return;
    }
    for (i = 0; i <= steps; ++i) {
        float t = (float)i / (float)steps;
        plot_px(pix, zbuf, width, height, (int)floorf(x0 + dx * t + 0.5f),
                (int)floorf(y0 + dy * t + 0.5f), iz0 + (iz1 - iz0) * t, rgb);
    }
}

/* CPU backup. The projection matches mvp_for() so snapshots agree with GL. */
static void raster(const Mesh *mesh, const Camera *cam, unsigned char *pix,
                   float *zbuf, int width, int height, bool cull, bool wire)
{
    Vec3 eye, right, up, forward;
    camera_basis(cam, &eye, &right, &up, &forward);
    float focal = 0.9f * (float)width;
    int count = width * height;
    for (int i = 0; i < count; ++i) {
        pix[i * 3] = 28;
        pix[i * 3 + 1] = 34;
        pix[i * 3 + 2] = 42;
        zbuf[i] = 0;
    }
    for (int t = 0; t < mesh->ntris; ++t) {
        const Tri *tri = &mesh->tris[t];
        Vec3 c0 = to_camera(mesh->verts[tri->i0], eye, right, up, forward);
        Vec3 c1 = to_camera(mesh->verts[tri->i1], eye, right, up, forward);
        Vec3 c2 = to_camera(mesh->verts[tri->i2], eye, right, up, forward);
        if (c0.z < 0.05f || c1.z < 0.05f || c2.z < 0.05f) {
            continue;
        }
        Vec3 n = vcross(vsub(c1, c0), vsub(c2, c0));
        if (cull && !tri->two_sided && n.z <= 0) {
            continue;
        }
        float s0x = (float)width * 0.5f + focal * c0.x / c0.z;
        float s0y = (float)height * 0.5f - focal * c0.y / c0.z;
        float s1x = (float)width * 0.5f + focal * c1.x / c1.z;
        float s1y = (float)height * 0.5f - focal * c1.y / c1.z;
        float s2x = (float)width * 0.5f + focal * c2.x / c2.z;
        float s2y = (float)height * 0.5f - focal * c2.y / c2.z;
        float iz0 = 1.0f / c0.z, iz1 = 1.0f / c1.z, iz2 = 1.0f / c2.z;
        if (wire) {
            unsigned char rgb[3];
            flat_color(tri, rgb);
            draw_edge(pix, zbuf, width, height, s0x, s0y, iz0, s1x, s1y, iz1, rgb);
            draw_edge(pix, zbuf, width, height, s1x, s1y, iz1, s2x, s2y, iz2, rgb);
            draw_edge(pix, zbuf, width, height, s2x, s2y, iz2, s0x, s0y, iz0, rgb);
            continue;
        }
        float area = (s1x - s0x) * (s2y - s0y) - (s2x - s0x) * (s1y - s0y);
        if (fabsf(area) < 1e-4f) {
            continue;
        }
        unsigned char rgb[3];
        shade(tri, right, up, forward, rgb);
        int minx = (int)fminf(s0x, fminf(s1x, s2x));
        int maxx = (int)fmaxf(s0x, fmaxf(s1x, s2x));
        int miny = (int)fminf(s0y, fminf(s1y, s2y));
        int maxy = (int)fmaxf(s0y, fmaxf(s1y, s2y));
        if (minx < 0) minx = 0;
        if (miny < 0) miny = 0;
        if (maxx >= width) maxx = width - 1;
        if (maxy >= height) maxy = height - 1;
        for (int y = miny; y <= maxy; ++y) {
            for (int x = minx; x <= maxx; ++x) {
                float px = (float)x + 0.5f;
                float py = (float)y + 0.5f;
                float w0 = ((s1x - px) * (s2y - py) - (s2x - px) * (s1y - py)) / area;
                float w1 = ((s2x - px) * (s0y - py) - (s0x - px) * (s2y - py)) / area;
                float w2 = 1.0f - w0 - w1;
                if (w0 < 0 || w1 < 0 || w2 < 0) {
                    continue;
                }
                float iz = w0 * iz0 + w1 * iz1 + w2 * iz2;
                int at = y * width + x;
                if (iz > zbuf[at]) {
                    zbuf[at] = iz;
                    pix[at * 3] = rgb[0];
                    pix[at * 3 + 1] = rgb[1];
                    pix[at * 3 + 2] = rgb[2];
                }
            }
        }
    }
}

static int write_bmp(const char *path, const unsigned char *pix, int width, int height)
{
    int stride = (width * 3 + 3) & ~3;
    int image = stride * height;
    unsigned char header[54];
    memset(header, 0, sizeof header);
    header[0] = 'B';
    header[1] = 'M';
    unsigned size = (unsigned)(54 + image);
    memcpy(header + 2, &size, 4);
    unsigned off = 54;
    memcpy(header + 10, &off, 4);
    unsigned dib = 40;
    memcpy(header + 14, &dib, 4);
    memcpy(header + 18, &width, 4);
    memcpy(header + 22, &height, 4);
    unsigned short planes = 1, bits = 24;
    memcpy(header + 26, &planes, 2);
    memcpy(header + 28, &bits, 2);
    memcpy(header + 34, &image, 4);
    FILE *fp = fopen(path, "wb");
    if (!fp) {
        fprintf(stderr, "cannot write %s\n", path);
        return -1;
    }
    unsigned char *row = malloc((size_t)stride);
    if (!row) {
        fprintf(stderr, "out of memory\n");
        fclose(fp);
        return -1;
    }
    fwrite(header, 1, sizeof header, fp);
    int padn = stride - width * 3;
    for (int y = height - 1; y >= 0; --y) {
        const unsigned char *src = pix + (size_t)y * (size_t)width * 3;
        for (int x = 0; x < width; ++x) {
            row[x * 3] = src[x * 3 + 2];
            row[x * 3 + 1] = src[x * 3 + 1];
            row[x * 3 + 2] = src[x * 3];
        }
        memset(row + width * 3, 0, (size_t)padn);
        fwrite(row, 1, (size_t)stride, fp);
    }
    free(row);
    fclose(fp);
    return 0;
}

/* Rebuild the software frame for a new pixel size. Returns 1 if the size
   changed, 0 if it did not, and -1 if the new frame could not be allocated.
   On failure the previous frame is left in place. */
static int frame_resize(SDL_Renderer *renderer, SDL_Texture **texture,
                        unsigned char **pix, float **zbuf, int *width, int *height,
                        int new_w, int new_h)
{
    if (new_w <= 0 || new_h <= 0 || (new_w == *width && new_h == *height)) {
        return 0;
    }
    if (new_w > 16384 || new_h > 16384) {
        return 0;
    }
    size_t pixels = (size_t)new_w * (size_t)new_h;
    unsigned char *next_pix = malloc(pixels * 3);
    float *next_z = malloc(pixels * sizeof(float));
    if (!next_pix || !next_z) {
        free(next_pix);
        free(next_z);
        fprintf(stderr, "out of memory\n");
        return -1;
    }
    SDL_Texture *next = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGB24,
                                          SDL_TEXTUREACCESS_STREAMING, new_w, new_h);
    if (!next) {
        free(next_pix);
        free(next_z);
        fprintf(stderr, "SDL texture: %s\n", SDL_GetError());
        return -1;
    }
    SDL_DestroyTexture(*texture);
    *texture = next;
    free(*pix);
    free(*zbuf);
    *pix = next_pix;
    *zbuf = next_z;
    *width = new_w;
    *height = new_h;
    return 1;
}

static int present(SDL_Renderer *renderer, SDL_Texture *texture,
                   const unsigned char *pix, int width,
                   const char *status, const char *help)
{
    if (!SDL_UpdateTexture(texture, NULL, pix, width * 3) ||
        !SDL_RenderClear(renderer) ||
        !SDL_RenderTexture(renderer, texture, NULL, NULL)) {
        fprintf(stderr, "SDL render: %s\n", SDL_GetError());
        return -1;
    }
    if (status && status[0]) {
        SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
        SDL_SetRenderDrawColor(renderer, 0, 0, 0, 190);
        SDL_FRect bar = {0, 0, (float)width, 30};
        SDL_RenderFillRect(renderer, &bar);
        SDL_SetRenderDrawColor(renderer, 255, 255, 255, 255);
        SDL_RenderDebugText(renderer, 8, 6, status);
        if (help && help[0]) {
            SDL_RenderDebugText(renderer, 8, 16, help);
        }
        SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_NONE);
    }
    if (!SDL_RenderPresent(renderer)) {
        fprintf(stderr, "SDL render: %s\n", SDL_GetError());
        return -1;
    }
    return 0;
}

static int parse_size(const char *text, int *width, int *height)
{
    return sscanf(text, "%dx%d", width, height) == 2 && *width > 0 && *height > 0;
}

static void usage(const char *argv0)
{
    fprintf(stderr,
            "Usage: %s FILE.obj [--size WxH] [--snapshot OUT.bmp] [--software] [--wireframe]\n"
            "       %s FILE.db [NAME] [--lod 0|1|2] [--size WxH] [--snapshot OUT.bmp]\n"
            "          [--software] [--wireframe]\n"
            "Draws with OpenGL ES 2, or OpenGL 3.3 when ES is unavailable.\n"
            "--software keeps the CPU rasterizer.\n"
            "Drag with the left button to orbit, scroll to zoom, C toggles culling, W toggles\n"
            "wireframe, R resets. Faces flagged double-sided stay visible from both sides.\n"
            "The window can be resized.\n"
            "In a database, left/right changes mesh, skipping one that cannot be drawn.\n"
            "Up/down changes LOD, / or Tab finds a name. Point lists are drawn as dots.\n"
            "With no NAME, the viewer opens a10 when that mesh is present.\n",
            argv0, argv0);
}

static int file_is_db(const char *path)
{
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        return -1;
    }
    unsigned char magic[4];
    size_t n = fread(magic, 1, 4, fp);
    fclose(fp);
    if (n < 4) {
        return 0;
    }
    uint32_t value = (uint32_t)magic[0] | ((uint32_t)magic[1] << 8) |
                     ((uint32_t)magic[2] << 16) | ((uint32_t)magic[3] << 24);
    return value == A10_DB_MAGIC ? 1 : 0;
}

static int name_match(const char *name, const char *query)
{
    size_t n = strlen(query);
    if (n == 0) {
        return 1;
    }
    for (const char *p = name; *p; ++p) {
        size_t i = 0;
        while (i < n && p[i] &&
               tolower((unsigned char)p[i]) == tolower((unsigned char)query[i])) {
            ++i;
        }
        if (i == n) {
            return 1;
        }
    }
    return 0;
}

static int first_lod(const DbMeshInfo *info)
{
    for (int i = 0; i < 3; ++i) {
        if (info->lod_off[i]) {
            return i;
        }
    }
    return -1;
}

static int lod_on(const DbMeshInfo *info, int prefer)
{
    if (prefer >= 0 && prefer < 3 && info->lod_off[prefer]) {
        return prefer;
    }
    return first_lod(info);
}

static int step_lod(const DbMeshInfo *info, int lod, int dir)
{
    for (int n = 1; n <= 3; ++n) {
        int cand = lod + dir * n;
        cand %= 3;
        if (cand < 0) {
            cand += 3;
        }
        if (info->lod_off[cand]) {
            return cand;
        }
    }
    return lod;
}

static int step_wrap(const DbFile *db, int index, int dir, const char *query)
{
    int i = index;
    for (int n = 0; n < db->nmeshes; ++n) {
        i += dir;
        if (i < 0) {
            i = db->nmeshes - 1;
        } else if (i >= db->nmeshes) {
            i = 0;
        }
        if (name_match(db->meshes[i].name, query)) {
            return i;
        }
    }
    return index;
}

static int step_stop(const DbFile *db, int index, int dir, const char *query)
{
    int i = index + dir;
    while (i >= 0 && i < db->nmeshes) {
        if (name_match(db->meshes[i].name, query)) {
            return i;
        }
        i += dir;
    }
    return index;
}

static int first_match(const DbFile *db, const char *query, int dir)
{
    int begin = dir > 0 ? 0 : db->nmeshes - 1;
    for (int n = 0; n < db->nmeshes; ++n) {
        int i = begin + dir * n;
        if (name_match(db->meshes[i].name, query)) {
            return i;
        }
    }
    return -1;
}

static int select_mesh(DbFile *db, int index, int lod, Mesh *mesh, Camera *cam,
                       Camera *home, int width, int height, int *epoch)
{
    Mesh next;
    memset(&next, 0, sizeof next);
    if (db_load(db, index, lod, &next) != 0) {
        return -1;
    }
    mesh_free(mesh);
    *mesh = next;
    *cam = camera_fit(mesh, width, height);
    *home = *cam;
    if (epoch) {
        *epoch += 1;
    }
    printf("%s lod %d: %d vertices, %d triangles, radius %.2f\n",
           db->meshes[index].name, lod, mesh->nverts, mesh->ntris, mesh->radius);
    return 0;
}

static void set_title(SDL_Window *window, const DbFile *db, int index, int lod)
{
    char title[160];
    snprintf(title, sizeof title, "%s  LOD %d", db->meshes[index].name, lod);
    SDL_SetWindowTitle(window, title);
}

typedef struct {
    DbFile *db;
    int *index;
    int *lod;
    int *prefer;
    Mesh *mesh;
    Camera *cam;
    Camera *home;
    int width;
    int height;
    SDL_Window *window;
    char *query;
    int *qlen;
    bool *searching;
    bool *cull;
    bool *wire;
    bool *dirty;
    bool *hud;
    int *epoch;
    bool *running;
} Browse;

static int neighbor(const Browse *b, int index, int dir, int wrap)
{
    return wrap ? step_wrap(b->db, index, dir, b->query)
                : step_stop(b->db, index, dir, b->query);
}

/* Returns 1 when index is on screen. A mesh that is already current counts
   as shown, so a search that lands on it does not reload. */
static int present_index(Browse *b, int index)
{
    int lod;
    if (index < 0 || index >= b->db->nmeshes) {
        return 0;
    }
    if (index == *b->index) {
        return 1;
    }
    lod = lod_on(&b->db->meshes[index], *b->prefer);
    if (lod < 0 ||
        select_mesh(b->db, index, lod, b->mesh, b->cam, b->home, b->width,
                    b->height, b->epoch) != 0) {
        return 0;
    }
    *b->index = index;
    *b->lod = lod;
    *b->dirty = true;
    set_title(b->window, b->db, index, lod);
    return 1;
}

/* Walk past a mesh whose LOD fails to load. dir is +1 or -1. */
static void show_index(Browse *b, int index, int dir)
{
    int guard;
    if (index < 0) {
        return;
    }
    if (present_index(b, index)) {
        return;
    }
    for (guard = 0; guard < b->db->nmeshes; ++guard) {
        int next = step_wrap(b->db, index, dir, b->query);
        if (next == index) {
            return;
        }
        index = next;
        if (present_index(b, index)) {
            return;
        }
    }
}

static void go_steps(Browse *b, int dir, int steps, int wrap)
{
    int index = *b->index;
    int shown = 0;
    int guard;
    for (guard = 0; guard < b->db->nmeshes && shown < steps; ++guard) {
        int next = neighbor(b, index, dir, wrap);
        if (next == index) {
            break;
        }
        index = next;
        if (present_index(b, index)) {
            shown++;
        }
    }
}

static void retarget(Browse *b)
{
    if (name_match(b->db->meshes[*b->index].name, b->query)) {
        *b->hud = true;
        return;
    }
    int found = first_match(b->db, b->query, 1);
    if (found < 0) {
        *b->hud = true;
        return;
    }
    show_index(b, found, 1);
    if (!*b->dirty) {
        *b->hud = true;
    }
}

static int query_char(unsigned char c)
{
    return isalnum(c) || c == '_' || c == '.' || c == '-' || c == '~';
}

static void query_append(char *query, int *qlen, const char *text)
{
    for (const unsigned char *p = (const unsigned char *)text; *p; ++p) {
        if (*qlen + 1 >= 64) {
            break;
        }
        if (!query_char(*p)) {
            continue;
        }
        query[(*qlen)++] = (char)*p;
    }
    query[*qlen] = '\0';
}

static int nav_key(SDL_Keycode key)
{
    return key == SDLK_LEFT || key == SDLK_RIGHT || key == SDLK_UP ||
           key == SDLK_DOWN || key == SDLK_PAGEUP || key == SDLK_PAGEDOWN ||
           key == SDLK_HOME || key == SDLK_END || key == SDLK_BACKSPACE;
}

static void db_key(Browse *b, const SDL_KeyboardEvent *ev)
{
    SDL_Keycode key = ev->key;
    if (ev->repeat && !nav_key(key)) {
        return;
    }
    if (*b->searching) {
        if (key == SDLK_BACKSPACE) {
            if (*b->qlen > 0) {
                b->query[--(*b->qlen)] = '\0';
                retarget(b);
            }
            return;
        }
        if (key == SDLK_ESCAPE) {
            b->query[0] = '\0';
            *b->qlen = 0;
            *b->searching = false;
            SDL_StopTextInput(b->window);
            retarget(b);
            return;
        }
        if (key == SDLK_RETURN || key == SDLK_KP_ENTER || key == SDLK_TAB) {
            *b->searching = false;
            SDL_StopTextInput(b->window);
            *b->hud = true;
            return;
        }
    } else {
        if (key == SDLK_ESCAPE) {
            *b->running = false;
            return;
        }
        if (!ev->repeat && key == SDLK_C) {
            *b->cull = !*b->cull;
            *b->dirty = true;
            return;
        }
        if (!ev->repeat && key == SDLK_W) {
            *b->wire = !*b->wire;
            *b->dirty = true;
            return;
        }
        if (!ev->repeat && key == SDLK_R) {
            *b->cam = *b->home;
            *b->dirty = true;
            return;
        }
        if (!ev->repeat && (key == SDLK_SLASH || key == SDLK_TAB ||
                            (key == SDLK_F && (ev->mod & SDL_KMOD_CTRL)))) {
            *b->searching = true;
            SDL_StartTextInput(b->window);
            *b->hud = true;
            return;
        }
        if (key == SDLK_BACKSPACE && *b->qlen > 0) {
            b->query[--(*b->qlen)] = '\0';
            retarget(b);
            return;
        }
    }
    if (key == SDLK_LEFT) {
        go_steps(b, -1, 1, 1);
    } else if (key == SDLK_RIGHT) {
        go_steps(b, 1, 1, 1);
    } else if (key == SDLK_PAGEUP) {
        go_steps(b, -1, 10, 0);
    } else if (key == SDLK_PAGEDOWN) {
        go_steps(b, 1, 10, 0);
    } else if (key == SDLK_HOME) {
        show_index(b, first_match(b->db, b->query, 1), 1);
    } else if (key == SDLK_END) {
        show_index(b, first_match(b->db, b->query, -1), -1);
    } else if (key == SDLK_UP || key == SDLK_DOWN) {
        int lod = step_lod(&b->db->meshes[*b->index], *b->lod, key == SDLK_UP ? -1 : 1);
        if (lod == *b->lod) {
            return;
        }
        if (select_mesh(b->db, *b->index, lod, b->mesh, b->cam, b->home, b->width,
                        b->height, b->epoch) != 0) {
            return;
        }
        *b->lod = lod;
        *b->prefer = lod;
        *b->dirty = true;
        set_title(b->window, b->db, *b->index, lod);
    }
}

static void overlay(const DbFile *db, int index, int lod, const Mesh *mesh,
                    const char *query, bool searching, char *status, size_t status_n,
                    char *help, size_t help_n)
{
    int which = 0;
    int total = 0;
    for (int i = 0; i < db->nmeshes; ++i) {
        if (!name_match(db->meshes[i].name, query)) {
            continue;
        }
        ++total;
        if (i == index) {
            which = total;
        }
    }
    const char *name = db->meshes[index].name;
    if (which > 0) {
        snprintf(status, status_n, "%s  LOD %d (%d..%d)  %d verts  %d tris  %d/%d",
                 name, lod, mesh->min_dist, mesh->max_dist, mesh->nverts,
                 mesh->ntris, which, total);
    } else {
        snprintf(status, status_n, "%s  LOD %d (%d..%d)  %d verts  %d tris",
                 name, lod, mesh->min_dist, mesh->max_dist, mesh->nverts, mesh->ntris);
    }
    if (searching) {
        snprintf(help, help_n, which ? "find: %s" : "find: %s  (no match)", query);
    } else if (query[0]) {
        snprintf(help, help_n,
                 "\"%s\"  left/right  up/down LOD  / find  Bksp  C cull  W wire  R reset",
                 query);
    } else {
        snprintf(help, help_n,
                 "left/right mesh  up/down LOD  / or Tab find  C cull  W wire  R reset");
    }
}

typedef struct {
    bool software;
    int epoch;
    int width;
    int height;
    GlView *gl;
    SDL_Window *window;
    SDL_Renderer *renderer;
    SDL_Texture *texture;
    unsigned char *pix;
    float *zbuf;
} View;

static void mat_mul(const float a[16], const float b[16], float out[16])
{
    float r[16];
    int c;
    int row;
    for (c = 0; c < 4; ++c) {
        for (row = 0; row < 4; ++row) {
            r[c * 4 + row] = a[0 * 4 + row] * b[c * 4 + 0] +
                             a[1 * 4 + row] * b[c * 4 + 1] +
                             a[2 * 4 + row] * b[c * 4 + 2] +
                             a[3 * 4 + row] * b[c * 4 + 3];
        }
    }
    memcpy(out, r, sizeof r);
}

/* Column-major projection * view. focal is 0.9 * width, matching raster().
   Camera +Z is forward and +Y is up. Near and far hug the model so a 16-bit
   depth buffer can separate it; 0.05 is the CPU's close reject. */
static void mvp_for(const Camera *cam, float radius, int width, int height,
                    float out[16], Vec3 *right, Vec3 *up, Vec3 *forward)
{
    Vec3 eye;
    float view[16];
    float proj[16];
    float near;
    float far;
    float span;
    float A;
    float B;
    camera_basis(cam, &eye, right, up, forward);
    view[0] = right->x;
    view[1] = up->x;
    view[2] = forward->x;
    view[3] = 0.0f;
    view[4] = right->y;
    view[5] = up->y;
    view[6] = forward->y;
    view[7] = 0.0f;
    view[8] = right->z;
    view[9] = up->z;
    view[10] = forward->z;
    view[11] = 0.0f;
    view[12] = -vdot(*right, eye);
    view[13] = -vdot(*up, eye);
    view[14] = -vdot(*forward, eye);
    view[15] = 1.0f;
    near = cam->distance - radius * 1.2f;
    if (near < 0.05f) {
        near = 0.05f;
    }
    far = cam->distance + radius * 1.2f + 1.0f;
    if (far < near + 1.0f) {
        far = near + 1.0f;
    }
    span = 1.8f * (float)width / (float)height;
    A = (far + near) / (far - near);
    B = (-2.0f * near * far) / (far - near);
    memset(proj, 0, sizeof proj);
    proj[0] = 1.8f;
    proj[5] = span;
    proj[10] = A;
    proj[11] = 1.0f;
    proj[14] = B;
    mat_mul(proj, view, out);
}

static void view_close(View *view)
{
    if (view->gl) {
        gl_view_destroy(view->gl);
        view->gl = NULL;
        view->window = NULL;
    } else {
        if (view->texture) {
            SDL_DestroyTexture(view->texture);
        }
        if (view->renderer) {
            SDL_DestroyRenderer(view->renderer);
        }
        if (view->window) {
            SDL_DestroyWindow(view->window);
        }
    }
    free(view->pix);
    free(view->zbuf);
    view->pix = NULL;
    view->zbuf = NULL;
    view->texture = NULL;
    view->renderer = NULL;
    view->window = NULL;
}

static int software_window(View *view, const char *title)
{
    int min_w = view->width < 64 ? view->width : 64;
    int min_h = view->height < 48 ? view->height : 48;
    view->window = SDL_CreateWindow(title, view->width, view->height, SDL_WINDOW_RESIZABLE);
    view->renderer = view->window ? SDL_CreateRenderer(view->window, NULL) : NULL;
    if (view->window) {
        SDL_SetWindowMinimumSize(view->window, min_w, min_h);
    }
    view->pix = calloc((size_t)view->width * (size_t)view->height, 3);
    view->zbuf = calloc((size_t)view->width * (size_t)view->height, sizeof(float));
    if (!view->pix || !view->zbuf) {
        fprintf(stderr, "out of memory\n");
        return -1;
    }
    view->texture = view->renderer
        ? SDL_CreateTexture(view->renderer, SDL_PIXELFORMAT_RGB24,
                            SDL_TEXTUREACCESS_STREAMING, view->width, view->height)
        : NULL;
    if (!view->window || !view->renderer || !view->texture) {
        fprintf(stderr, "SDL setup: %s\n", SDL_GetError());
        return -1;
    }
    return 0;
}

static int adopt_pixel_size(View *view)
{
    int pixel_w = 0;
    int pixel_h = 0;
    if (!view->window || !SDL_GetWindowSizeInPixels(view->window, &pixel_w, &pixel_h)) {
        return 0;
    }
    if (view->software) {
        return frame_resize(view->renderer, &view->texture, &view->pix, &view->zbuf,
                            &view->width, &view->height, pixel_w, pixel_h);
    }
    if (pixel_w <= 0 || pixel_h <= 0 ||
        (pixel_w == view->width && pixel_h == view->height)) {
        return 0;
    }
    if (pixel_w > 16384 || pixel_h > 16384) {
        return 0;
    }
    view->width = pixel_w;
    view->height = pixel_h;
    return 1;
}

static int redraw(View *view, const Mesh *mesh, const Camera *cam, bool cull,
                  bool wire, const char *status, const char *help, int show)
{
    if (view->software) {
        raster(mesh, cam, view->pix, view->zbuf, view->width, view->height, cull,
               wire);
        if (!show) {
            return 0;
        }
        return present(view->renderer, view->texture, view->pix, view->width, status, help);
    }
    {
        Vec3 right;
        Vec3 up;
        Vec3 forward;
        float mvp[16];
        mvp_for(cam, mesh->radius, view->width, view->height, mvp, &right, &up, &forward);
        if (gl_view_draw(view->gl, mesh, view->epoch, mvp, right, up, forward,
                         view->width, view->height, cull, wire) != 0) {
            fprintf(stderr, "OpenGL: %s\n", SDL_GetError());
            return -1;
        }
        if (!show) {
            return 0;
        }
        if (gl_view_present(view->gl, status, help) != 0) {
            fprintf(stderr, "OpenGL: %s\n", SDL_GetError());
            return -1;
        }
    }
    return 0;
}

static int show_frame(View *view, const char *status, const char *help)
{
    if (view->software) {
        return present(view->renderer, view->texture, view->pix, view->width, status, help);
    }
    if (gl_view_present(view->gl, status, help) != 0) {
        fprintf(stderr, "OpenGL: %s\n", SDL_GetError());
        return -1;
    }
    return 0;
}

static int save_view(View *view, const char *path)
{
    unsigned char *pix;
    int rc;
    if (view->software) {
        return write_bmp(path, view->pix, view->width, view->height);
    }
    pix = malloc((size_t)view->width * (size_t)view->height * 3u);
    if (!pix) {
        fprintf(stderr, "out of memory\n");
        return -1;
    }
    rc = gl_view_read(view->gl, pix, view->width, view->height);
    if (rc == 0) {
        rc = write_bmp(path, pix, view->width, view->height);
    } else {
        fprintf(stderr, "OpenGL read: %s\n", SDL_GetError());
    }
    free(pix);
    return rc;
}

static int software_snapshot(const Mesh *mesh, const Camera *cam, int width,
                             int height, bool cull, bool wire, const char *path)
{
    unsigned char *pix = calloc((size_t)width * (size_t)height, 3);
    float *zbuf = calloc((size_t)width * (size_t)height, sizeof(float));
    int rc;
    printf("renderer: software\n");
    fflush(stdout);
    if (!pix || !zbuf) {
        fprintf(stderr, "out of memory\n");
        free(pix);
        free(zbuf);
        return 1;
    }
    raster(mesh, cam, pix, zbuf, width, height, cull, wire);
    rc = write_bmp(path, pix, width, height);
    free(pix);
    free(zbuf);
    return rc == 0 ? 0 : 1;
}

int main(int argc, char **argv)
{
    const char *file = NULL;
    const char *mesh_name = NULL;
    const char *snapshot = NULL;
    int lod_arg = -1;
    int resize_w = 0;
    int resize_h = 0;
    int width = 960;
    int height = 720;
    bool software = false;
    bool wire = false;
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--snapshot") == 0 && i + 1 < argc) {
            snapshot = argv[++i];
        } else if (strcmp(argv[i], "--size") == 0 && i + 1 < argc) {
            if (!parse_size(argv[++i], &width, &height)) {
                fprintf(stderr, "size must be WxH\n");
                return 2;
            }
        } else if (strcmp(argv[i], "--resize") == 0 && i + 1 < argc) {
            if (!parse_size(argv[++i], &resize_w, &resize_h)) {
                fprintf(stderr, "resize must be WxH\n");
                return 2;
            }
        } else if (strcmp(argv[i], "--software") == 0) {
            software = true;
        } else if (strcmp(argv[i], "--wireframe") == 0) {
            wire = true;
        } else if (strcmp(argv[i], "--lod") == 0 && i + 1 < argc) {
            int value = -1;
            if (sscanf(argv[++i], "%d", &value) != 1 || value < 0 || value > 2) {
                fprintf(stderr, "lod must be 0, 1 or 2\n");
                return 2;
            }
            lod_arg = value;
        } else if (!file) {
            file = argv[i];
        } else if (!mesh_name) {
            mesh_name = argv[i];
        } else {
            file = NULL;
            break;
        }
    }
    if (!file) {
        usage(argv[0]);
        return 2;
    }

    int kind = file_is_db(file);
    if (kind < 0) {
        fprintf(stderr, "cannot open %s\n", file);
        return 1;
    }
    DbFile database;
    memset(&database, 0, sizeof database);
    Mesh mesh;
    memset(&mesh, 0, sizeof mesh);
    Camera cam;
    Camera home;
    memset(&cam, 0, sizeof cam);
    memset(&home, 0, sizeof home);
    int index = 0;
    int lod = 0;
    int prefer = lod_arg >= 0 ? lod_arg : 0;
    int epoch = 0;
    bool using_db = kind == 1;
    if (using_db) {
        if (db_open(file, &database) != 0) {
            return 1;
        }
        if (mesh_name) {
            index = db_find(&database, mesh_name);
            if (index < 0) {
                fprintf(stderr, "no mesh named %s\n", mesh_name);
                db_close(&database);
                return 1;
            }
        } else {
            int a10 = db_find(&database, "a10");
            index = a10 >= 0 ? a10 : 0;
        }
        if (lod_arg >= 0 && !database.meshes[index].lod_off[lod_arg]) {
            fprintf(stderr, "LOD %d is not present on %s\n", lod_arg,
                    database.meshes[index].name);
            db_close(&database);
            return 1;
        }
        lod = lod_on(&database.meshes[index], prefer);
        if (lod < 0 ||
            select_mesh(&database, index, lod, &mesh, &cam, &home, width, height,
                        &epoch) != 0) {
            db_close(&database);
            mesh_free(&mesh);
            return 1;
        }
    } else {
        if (mesh_name || lod_arg >= 0) {
            usage(argv[0]);
            return 2;
        }
        if (load_obj(&mesh, file) != 0) {
            mesh_free(&mesh);
            return 1;
        }
        epoch = 1;
        printf("%s: %d vertices, %d triangles, radius %.2f\n", file, mesh.nverts,
               mesh.ntris, mesh.radius);
        cam = camera_fit(&mesh, width, height);
        home = cam;
    }

    int sdl = 0;
    int rc = 0;
    bool cull = true;
    bool searching = false;
    View view;
    char title[160];
    char status[256];
    char help[256];
    const char *status_line = NULL;
    const char *help_line = NULL;
    memset(&view, 0, sizeof view);
    view.width = width;
    view.height = height;
    view.epoch = epoch;
    if (software && snapshot && resize_w == 0) {
        rc = software_snapshot(&mesh, &cam, width, height, cull, wire, snapshot);
        goto done;
    }
    if (using_db) {
        snprintf(title, sizeof title, "%s  LOD %d", database.meshes[index].name, lod);
    } else {
        snprintf(title, sizeof title, "A-10 Cuba! model viewer");
    }
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        if (snapshot && resize_w == 0) {
            fprintf(stderr, "OpenGL unavailable (%s); using the software renderer\n",
                    SDL_GetError());
            rc = software_snapshot(&mesh, &cam, width, height, cull, wire, snapshot);
            goto done;
        }
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        rc = 1;
        goto done;
    }
    sdl = 1;
    if (!software) {
        view.gl = gl_view_open(title, width, height, snapshot != NULL && resize_w == 0);
        if (!view.gl) {
            fprintf(stderr, "OpenGL unavailable (%s); using the software renderer\n",
                    SDL_GetError());
            software = true;
        }
    }
    view.software = software;
    if (view.gl) {
        view.window = gl_view_window(view.gl);
        printf("renderer: %s (%s)\n", gl_view_name(view.gl), gl_view_detail(view.gl));
        fflush(stdout);
    } else if (snapshot && resize_w == 0) {
        rc = software_snapshot(&mesh, &cam, width, height, cull, wire, snapshot);
        goto done;
    } else {
        printf("renderer: software\n");
        fflush(stdout);
        if (software_window(&view, title) != 0) {
            rc = 1;
            goto done;
        }
    }
    if (resize_w > 0) {
        SDL_Event pump;
        SDL_SetWindowSize(view.window, resize_w, resize_h);
        SDL_SyncWindow(view.window);
        while (SDL_PollEvent(&pump)) {
            /* Drop the resize events. The pixel size is read below. */
        }
    }
    if (!(snapshot && resize_w == 0)) {
        if (adopt_pixel_size(&view) < 0) {
            rc = 1;
            goto done;
        }
    }
    if (using_db && !snapshot) {
        printf("%d meshes. Left/right steps, skipping a mesh that cannot be drawn.\n"
               "Page up/down jumps 10, Home and End jump to the ends, and up/down\n"
               "changes LOD.\n",
               database.nmeshes);
        printf("/ or Tab finds a name, ignoring case. C toggles culling, W toggles wireframe,\n"
               "R resets the camera.\n");
        overlay(&database, index, lod, &mesh, "", false, status, sizeof status,
                help, sizeof help);
        status_line = status;
        help_line = help;
    }
    if (redraw(&view, &mesh, &cam, cull, wire, status_line, help_line, snapshot ? 0 : 1) != 0) {
        rc = 1;
        goto done;
    }
    if (snapshot) {
        rc = save_view(&view, snapshot) == 0 ? 0 : 1;
        goto done;
    }
    {
        char query[64];
        int qlen = 0;
        bool dragging = false;
        bool running = true;
        Browse browse = {
            &database, &index, &lod, &prefer, &mesh, &cam, &home, view.width, view.height,
            view.window, query, &qlen, &searching, &cull, &wire, NULL, NULL, &view.epoch,
            &running
        };
        query[0] = '\0';
        while (running) {
            SDL_Event event;
            bool dirty = false;
            bool hud = false;
            int resized = 0;
            browse.dirty = &dirty;
            browse.hud = &hud;
            while (SDL_PollEvent(&event)) {
                if (event.type == SDL_EVENT_QUIT) {
                    running = false;
                } else if (event.type == SDL_EVENT_WINDOW_RESIZED ||
                           event.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) {
                    resized = 1;
                } else if (event.type == SDL_EVENT_KEY_DOWN && using_db) {
                    db_key(&browse, &event.key);
                } else if (event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat) {
                    if (event.key.key == SDLK_ESCAPE) {
                        running = false;
                    } else if (event.key.key == SDLK_R) {
                        cam = home;
                        dirty = true;
                    } else if (event.key.key == SDLK_C) {
                        cull = !cull;
                        dirty = true;
                    } else if (event.key.key == SDLK_W) {
                        wire = !wire;
                        dirty = true;
                    }
                } else if (event.type == SDL_EVENT_TEXT_INPUT && using_db && searching) {
                    int before = qlen;
                    query_append(query, &qlen, event.text.text);
                    if (qlen != before) {
                        retarget(&browse);
                    }
                } else if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN &&
                           event.button.button == SDL_BUTTON_LEFT) {
                    dragging = true;
                } else if (event.type == SDL_EVENT_MOUSE_BUTTON_UP &&
                           event.button.button == SDL_BUTTON_LEFT) {
                    dragging = false;
                } else if (event.type == SDL_EVENT_MOUSE_MOTION && dragging) {
                    cam.yaw += event.motion.xrel * 0.01f;
                    cam.pitch -= event.motion.yrel * 0.01f;
                    if (cam.pitch > 1.45f) cam.pitch = 1.45f;
                    if (cam.pitch < -1.45f) cam.pitch = -1.45f;
                    dirty = true;
                } else if (event.type == SDL_EVENT_MOUSE_WHEEL) {
                    float step = event.wheel.y < 0 ? 1.1f : 0.9f;
                    cam.distance *= step;
                    if (cam.distance < mesh.radius * 0.2f) {
                        cam.distance = mesh.radius * 0.2f;
                    }
                    dirty = true;
                }
            }
            if (resized) {
                int changed = adopt_pixel_size(&view);
                if (changed < 0) {
                    rc = 1;
                    break;
                }
                if (changed == 1) {
                    browse.width = view.width;
                    browse.height = view.height;
                    dirty = true;
                }
            }
            if (using_db && (dirty || hud)) {
                overlay(&database, index, lod, &mesh, query, searching, status,
                        sizeof status, help, sizeof help);
                status_line = status;
                help_line = help;
            }
            if (dirty) {
                if (redraw(&view, &mesh, &cam, cull, wire, status_line, help_line, 1) != 0) {
                    rc = 1;
                    break;
                }
            } else if (hud) {
                if (show_frame(&view, status_line, help_line) != 0) {
                    rc = 1;
                    break;
                }
            }
            SDL_Delay(10);
        }
    }
done:
    if (searching && view.window) {
        SDL_StopTextInput(view.window);
    }
    view_close(&view);
    if (sdl) {
        SDL_Quit();
    }
    mesh_free(&mesh);
    db_close(&database);
    return rc;
}
