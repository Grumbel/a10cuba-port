/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include <SDL3/SDL.h>

#include <ctype.h>
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    float x, y, z;
} Vec3;

typedef struct {
    float r, g, b;
} Rgb;

typedef struct {
    char *name;
    Rgb kd;
} Material;

typedef struct {
    int i0, i1, i2;
    Vec3 normal;
    bool lit;
    Rgb color;
} Tri;

typedef struct {
    Vec3 *verts;
    int nverts;
    Vec3 *norms;
    int nnorms;
    Material *mats;
    int nmats;
    Tri *tris;
    int ntris;
    Vec3 center;
    float radius;
} Mesh;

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

static void mesh_free(Mesh *mesh)
{
    for (int i = 0; i < mesh->nmats; ++i) {
        free(mesh->mats[i].name);
    }
    free(mesh->verts);
    free(mesh->norms);
    free(mesh->mats);
    free(mesh->tris);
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

static Material *find_mat(Mesh *mesh, const char *name)
{
    for (int i = 0; i < mesh->nmats; ++i) {
        if (strcmp(mesh->mats[i].name, name) == 0) {
            return &mesh->mats[i];
        }
    }
    return NULL;
}

static void load_mtl(Mesh *mesh, const char *path)
{
    FILE *fp = fopen(path, "r");
    if (!fp) {
        fprintf(stderr, "cannot open material library %s\n", path);
        return;
    }
    char line[512];
    Material *cur = NULL;
    int cap = 0;
    while (fgets(line, sizeof line, fp)) {
        char *s = trim(line);
        char *hash = strchr(s, '#');
        if (hash) {
            *hash = '\0';
            s = trim(s);
        }
        if (strncmp(s, "newmtl ", 7) == 0) {
            mesh->mats = grow(mesh->mats, mesh->nmats, &cap, sizeof(Material));
            cur = &mesh->mats[mesh->nmats++];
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
                fclose(fp);
                return -1;
            }
            mesh->verts = grow(mesh->verts, mesh->nverts, &vcap, sizeof(Vec3));
            mesh->verts[mesh->nverts++] = v;
        } else if (strncmp(s, "vn ", 3) == 0) {
            Vec3 v;
            if (sscanf(s + 3, "%f %f %f", &v.x, &v.y, &v.z) != 3) {
                fclose(fp);
                return -1;
            }
            mesh->norms = grow(mesh->norms, mesh->nnorms, &ncap, sizeof(Vec3));
            mesh->norms[mesh->nnorms++] = vnorm(v);
        } else if (strncmp(s, "mtllib ", 7) == 0) {
            const char *name = trim(s + 7);
            size_t dlen = strlen(directory);
            size_t nlen = strlen(name);
            char mtl[1024];
            if (dlen + 1 + nlen + 1 > sizeof mtl) {
                fprintf(stderr, "material path is too long\n");
                fclose(fp);
                return -1;
            }
            memcpy(mtl, directory, dlen);
            mtl[dlen] = '/';
            memcpy(mtl + dlen + 1, name, nlen + 1);
            load_mtl(mesh, mtl);
        } else if (strncmp(s, "usemtl ", 7) == 0) {
            Material *mat = find_mat(mesh, trim(s + 7));
            color = mat ? mat->kd : (Rgb){0.75f, 0.75f, 0.75f};
        } else if (strncmp(s, "f ", 2) == 0) {
            int idx[64], nidx[64], n = 0;
            char *tok = strtok(s + 2, " \t");
            while (tok && n < 64) {
                if (parse_index(tok, &idx[n], &nidx[n]) != 0) {
                    fclose(fp);
                    return -1;
                }
                if (idx[n] > mesh->nverts || (nidx[n] && nidx[n] > mesh->nnorms)) {
                    fclose(fp);
                    return -1;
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
                normal = mesh->norms[nidx[0] - 1];
            }
            for (int k = 1; k + 1 < n; ++k) {
                mesh->tris = grow(mesh->tris, mesh->ntris, &tcap, sizeof(Tri));
                Tri *tri = &mesh->tris[mesh->ntris++];
                tri->i0 = idx[0] - 1;
                tri->i1 = idx[k] - 1;
                tri->i2 = idx[k + 1] - 1;
                tri->normal = normal;
                tri->lit = lit;
                tri->color = color;
            }
        }
    }
    fclose(fp);
    if (!mesh->nverts || !mesh->ntris) {
        fprintf(stderr, "%s has no triangles\n", path);
        return -1;
    }
    Vec3 lo = mesh->verts[0], hi = mesh->verts[0];
    for (int i = 1; i < mesh->nverts; ++i) {
        Vec3 v = mesh->verts[i];
        if (v.x < lo.x) lo.x = v.x;
        if (v.y < lo.y) lo.y = v.y;
        if (v.z < lo.z) lo.z = v.z;
        if (v.x > hi.x) hi.x = v.x;
        if (v.y > hi.y) hi.y = v.y;
        if (v.z > hi.z) hi.z = v.z;
    }
    mesh->center = vec3((lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f,
                        (lo.z + hi.z) * 0.5f);
    mesh->radius = 1.0f;
    for (int i = 0; i < mesh->nverts; ++i) {
        float d = sqrtf(vdot(vsub(mesh->verts[i], mesh->center),
                             vsub(mesh->verts[i], mesh->center)));
        if (d > mesh->radius) {
            mesh->radius = d;
        }
    }
    return 0;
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

static void raster(const Mesh *mesh, const Camera *cam, unsigned char *pix,
                   float *zbuf, int width, int height, bool cull)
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
        if (cull && n.z <= 0) {
            continue;
        }
        float s0x = (float)width * 0.5f + focal * c0.x / c0.z;
        float s0y = (float)height * 0.5f - focal * c0.y / c0.z;
        float s1x = (float)width * 0.5f + focal * c1.x / c1.z;
        float s1y = (float)height * 0.5f - focal * c1.y / c1.z;
        float s2x = (float)width * 0.5f + focal * c2.x / c2.z;
        float s2y = (float)height * 0.5f - focal * c2.y / c2.z;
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
        float iz0 = 1.0f / c0.z, iz1 = 1.0f / c1.z, iz2 = 1.0f / c2.z;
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

static int present(SDL_Renderer *renderer, SDL_Texture *texture,
                   const unsigned char *pix, int width)
{
    if (!SDL_UpdateTexture(texture, NULL, pix, width * 3) ||
        !SDL_RenderClear(renderer) ||
        !SDL_RenderTexture(renderer, texture, NULL, NULL) ||
        !SDL_RenderPresent(renderer)) {
        fprintf(stderr, "SDL render: %s\n", SDL_GetError());
        return -1;
    }
    return 0;
}

static int parse_size(const char *text, int *width, int *height)
{
    return sscanf(text, "%dx%d", width, height) == 2 && *width > 0 && *height > 0;
}

int main(int argc, char **argv)
{
    const char *obj = NULL;
    const char *snapshot = NULL;
    int width = 960;
    int height = 720;
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--snapshot") == 0 && i + 1 < argc) {
            snapshot = argv[++i];
        } else if (strcmp(argv[i], "--size") == 0 && i + 1 < argc) {
            if (!parse_size(argv[++i], &width, &height)) {
                fprintf(stderr, "size must be WxH\n");
                return 2;
            }
        } else if (!obj) {
            obj = argv[i];
        } else {
            obj = NULL;
            break;
        }
    }
    if (!obj) {
        fprintf(stderr, "Usage: %s FILE.obj [--size WxH] [--snapshot OUT.bmp]\n",
                argv[0]);
        return 2;
    }

    Mesh mesh;
    if (load_obj(&mesh, obj) != 0) {
        mesh_free(&mesh);
        return 1;
    }
    printf("%s: %d vertices, %d triangles, radius %.2f\n", obj, mesh.nverts,
           mesh.ntris, mesh.radius);
    Camera cam = camera_fit(&mesh, width, height);
    unsigned char *pix = calloc((size_t)width * (size_t)height, 3);
    float *zbuf = calloc((size_t)width * (size_t)height, sizeof(float));
    if (!pix || !zbuf) {
        fprintf(stderr, "out of memory\n");
        return 1;
    }
    bool cull = true;
    raster(&mesh, &cam, pix, zbuf, width, height, cull);
    if (snapshot) {
        int rc = write_bmp(snapshot, pix, width, height);
        free(pix);
        free(zbuf);
        mesh_free(&mesh);
        return rc == 0 ? 0 : 1;
    }

    if (!SDL_Init(SDL_INIT_VIDEO)) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        free(pix);
        free(zbuf);
        mesh_free(&mesh);
        return 1;
    }
    SDL_Window *window = SDL_CreateWindow("A-10 Cuba! model viewer", width, height, 0);
    SDL_Renderer *renderer = window ? SDL_CreateRenderer(window, NULL) : NULL;
    SDL_Texture *texture = renderer
        ? SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGB24,
                            SDL_TEXTUREACCESS_STREAMING, width, height)
        : NULL;
    if (!texture || present(renderer, texture, pix, width) != 0) {
        fprintf(stderr, "SDL setup: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }
    Camera home = cam;
    bool dragging = false;
    bool running = true;
    while (running) {
        SDL_Event event;
        bool dirty = false;
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_EVENT_QUIT ||
                (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_ESCAPE)) {
                running = false;
            } else if (event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat) {
                if (event.key.key == SDLK_R) {
                    cam = home;
                    dirty = true;
                } else if (event.key.key == SDLK_C) {
                    cull = !cull;
                    dirty = true;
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
        if (dirty) {
            raster(&mesh, &cam, pix, zbuf, width, height, cull);
            if (present(renderer, texture, pix, width) != 0) {
                break;
            }
        }
        SDL_Delay(10);
    }
    SDL_DestroyTexture(texture);
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    free(pix);
    free(zbuf);
    mesh_free(&mesh);
    return 0;
}
