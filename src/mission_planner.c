/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

/* Tactical Map: edit the flight paths of a mission before flying it.
   Modelled on the map of the Mac game A-10 Attack!. See docs/tactical-map.md. */
#include "db_mesh.h"
#include "mission_plan.h"
#include "app_hooks.h"
#include "planner.h"

#include <SDL3/SDL.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { PANEL = 352, STATUS = 20, ROW = 14, MAX_BUTTONS = 160 };

/* A nautical mile. World units are tenths of a foot. */
static const double MILE = 60761.0;

typedef struct {
    float x[3], z[3];
    SDL_FColor color;
} MapTri;

typedef struct {
    int first, count;
    float x, z, radius;
} MapObject;

typedef enum {
    DO_NONE, DO_MISSION, DO_UNIT, DO_POINT, DO_STEP, DO_TOGGLE, DO_NEW, DO_DELETE,
    DO_SAVE, DO_FLY, DO_ENEMIES, DO_GRID,
} Action;

typedef struct {
    SDL_FRect box;
    Action action;
    const char *command;
    int arg;
} Button;

typedef struct {
    Plan plan;
    DbFile db, terrain;
    bool has_terrain;
    const char *output;
    int mission, unit, point;
    bool enemies, grid, dragging, panning, moved, quit_asked;
    int limit;
    bool running, fly;

    MapTri *tris;
    int ntris;
    MapObject *objects;
    int nobjects;

    SDL_Renderer *renderer;
    SDL_Texture *map;
    bool map_stale;
    int width, height; /* Of the picture. */
    double cx, cz, scale; /* Centre and world units per pixel. */
    float press_x, press_y;
    bool pad;               /* the gamepad moves the pointer */
    float at_x, at_y;
    double stick[6];        /* left, right, triggers */
    Uint64 stick_time;

    Button buttons[MAX_BUTTONS];
    int nbuttons;
    SDL_FRect chits[512];
    char message[160];
} Planner;

static const char *const target_names[] = {
    "none", "aircraft", "helicopter", "tank", "vehicle", "anti-air", "radar", "ship",
    "weapons", "runway", "fuel", "ammo", "HQ", "factory", "power",
};

static PlanMission *mission(Planner *p)
{
    return &p->plan.missions[p->mission];
}

static PlanUnit *unit(Planner *p)
{
    return p->unit >= 0 ? &mission(p)->units[p->unit] : NULL;
}

static const PlanPath *path_of(const Planner *p, const PlanUnit *u)
{
    return u && u->path >= 0 ? p->plan.paths[u->path] : NULL;
}

static float map_width(const Planner *p)
{
    return (float)(p->width - PANEL);
}

static float map_height(const Planner *p)
{
    return (float)(p->height - STATUS);
}

static SDL_FPoint to_screen(const Planner *p, double x, double z)
{
    return (SDL_FPoint){(float)(map_width(p) / 2 + (x - p->cx) / p->scale),
                        (float)(map_height(p) / 2 - (z - p->cz) / p->scale)};
}

static void to_world(const Planner *p, float sx, float sy, double *x, double *z)
{
    *x = p->cx + (sx - map_width(p) / 2) * p->scale;
    *z = p->cz - (sy - map_height(p) / 2) * p->scale;
}

static void color(Planner *p, int r, int g, int b)
{
    SDL_SetRenderDrawColor(p->renderer, (Uint8)r, (Uint8)g, (Uint8)b, 255);
}

static void text(Planner *p, float x, float y, const char *s)
{
    SDL_RenderDebugText(p->renderer, x, y, s);
}

static Vec3 rotate(const Placement *p, Vec3 v)
{
    return (Vec3){v.x * p->x.x + v.y * p->y.x + v.z * p->z.x,
                  v.x * p->x.y + v.y * p->y.y + v.z * p->z.y,
                  v.x * p->x.z + v.y * p->y.z + v.z * p->z.z};
}

/* Flatten the static world once. Order is painting order. */
static int build_map(Planner *p)
{
    Scene scene = {0};
    free(p->tris);
    free(p->objects);
    p->tris = NULL;
    p->objects = NULL;
    p->ntris = p->nobjects = 0;
    p->map_stale = true;
    if (db_load_group(&p->db, mission(p)->name, 2, p->has_terrain ? &p->terrain : NULL,
                      &scene) != 0) {
        return -1;
    }
    size_t total = 0;
    for (int i = 0; i < scene.ninstances; ++i) {
        total += (size_t)scene.meshes[scene.instances[i].mesh].ntris;
    }
    p->tris = malloc((total + 1) * sizeof *p->tris);
    p->objects = malloc(((size_t)scene.ninstances + 1) * sizeof *p->objects);
    if (!p->tris || !p->objects) {
        scene_free(&scene);
        return -1;
    }
    const Vec3 sun = {-0.45f, 0.77f, 0.45f};
    for (int n = 0; n < scene.ninstances; ++n) {
        int i = (scene.first_terrain + n) % scene.ninstances;
        const Placement *at = &scene.instances[i].placement;
        const Mesh *mesh = &scene.meshes[scene.instances[i].mesh];
        Vec3 c = rotate(at, mesh->center);
        MapObject *object = &p->objects[p->nobjects++];
        *object = (MapObject){p->ntris, 0, c.x + at->pos.x, c.z + at->pos.z, mesh->radius};
        for (int t = 0; t < mesh->ntris; ++t) {
            const Tri *tri = &mesh->tris[t];
            Vec3 normal = rotate(at, tri->normal);
            if (normal.y <= 0 && !tri->two_sided) {
                continue; /* Seen from below. */
            }
            float light = 1;
            if (tri->lit) {
                float d = normal.x * sun.x + fabsf(normal.y) * sun.y + normal.z * sun.z;
                float length = sqrtf(normal.x * normal.x + normal.y * normal.y +
                                     normal.z * normal.z);
                light = 0.45f + 0.7f * fmaxf(0, length > 0 ? d / length : 1);
            }
            MapTri *out = &p->tris[p->ntris++];
            const int corners[3] = {tri->i0, tri->i1, tri->i2};
            for (int k = 0; k < 3; ++k) {
                Vec3 v = rotate(at, mesh->verts[corners[k]]);
                out->x[k] = v.x + at->pos.x;
                out->z[k] = v.z + at->pos.z;
            }
            out->color = (SDL_FColor){fminf(1, tri->color.r * light),
                                      fminf(1, tri->color.g * light),
                                      fminf(1, tri->color.b * light), 1};
        }
        object->count = p->ntris - object->first;
    }
    scene_free(&scene);
    return 0;
}

static void draw_map(Planner *p)
{
    enum { BATCH = 3072 };
    static SDL_Vertex vertices[BATCH];
    int n = 0;
    SDL_SetRenderTarget(p->renderer, p->map);
    color(p, 22, 58, 92); /* Open sea. */
    SDL_RenderClear(p->renderer);
    double half_w = map_width(p) / 2 * p->scale, half_h = map_height(p) / 2 * p->scale;
    for (int i = 0; i < p->nobjects; ++i) {
        const MapObject *o = &p->objects[i];
        if (fabs(o->x - p->cx) > half_w + o->radius || fabs(o->z - p->cz) > half_h + o->radius ||
            o->radius < p->scale * 0.4) {
            continue;
        }
        for (int t = o->first; t < o->first + o->count; ++t) {
            const MapTri *tri = &p->tris[t];
            for (int k = 0; k < 3; ++k) {
                vertices[n].position = to_screen(p, tri->x[k], tri->z[k]);
                vertices[n++].color = tri->color;
            }
            if (n == BATCH) {
                SDL_RenderGeometry(p->renderer, NULL, vertices, n, NULL, 0);
                n = 0;
            }
        }
    }
    if (n) {
        SDL_RenderGeometry(p->renderer, NULL, vertices, n, NULL, 0);
    }
    SDL_SetRenderTarget(p->renderer, NULL);
    p->map_stale = false;
}

static bool visible(const Planner *p, const PlanUnit *u)
{
    return p->enemies || u->side == 1 || u->discovered;
}

/* Launchers, radars, tanks of fuel and ships at anchor stay put. */
static bool can_move(const PlanUnit *u)
{
    static const char *const fixed[] = {"sam", "aaa", "rad", "oil", "cg", "ff", "pm"};
    for (size_t i = 0; i < SDL_arraysize(fixed); ++i) {
        if (!strcmp(u->brain, fixed[i])) {
            return false;
        }
    }
    return true;
}

/* Frame everything the player knows about. */
static void frame_mission(Planner *p)
{
    double x0 = INFINITY, z0 = INFINITY, x1 = -INFINITY, z1 = -INFINITY;
    for (int i = 0; i < mission(p)->nunits; ++i) {
        const PlanUnit *u = &mission(p)->units[i];
        const PlanPath *path = path_of(p, u);
        if (!visible(p, u)) {
            continue;
        }
        x0 = fmin(x0, u->x), x1 = fmax(x1, u->x);
        z0 = fmin(z0, u->z), z1 = fmax(z1, u->z);
        for (int k = 0; path && k < path->npoints; ++k) {
            x0 = fmin(x0, path->points[k].x), x1 = fmax(x1, path->points[k].x);
            z0 = fmin(z0, path->points[k].z), z1 = fmax(z1, path->points[k].z);
        }
    }
    if (x0 > x1) {
        x0 = z0 = -10 * MILE;
        x1 = z1 = 10 * MILE;
    }
    p->cx = (x0 + x1) / 2;
    p->cz = (z0 + z1) / 2;
    p->scale = fmax(5 * MILE, fmax((x1 - x0) / map_width(p), (z1 - z0) / map_height(p)) * 1.25 *
                              fmin(map_width(p), map_height(p))) /
               fmin(map_width(p), map_height(p));
    p->map_stale = true;
}

static int select_mission(Planner *p, int index)
{
    p->mission = index;
    p->unit = p->point = -1;
    /* Start with the aircraft that has no computer pilot. */
    for (int i = 0; i < mission(p)->nunits; ++i) {
        const PlanUnit *u = &mission(p)->units[i];
        if (!u->pilot && !strcmp(u->brain, "a10") && (p->unit < 0 || path_of(p, u))) {
            p->unit = i;
            if (path_of(p, u)) {
                break;
            }
        }
    }
    frame_mission(p);
    return build_map(p);
}

/* Missions without units are left over in the shipped files. */
static int step_mission(const Planner *p, int from, int delta)
{
    for (int i = from + delta; i >= 0 && i < p->limit; i += delta) {
        if (p->plan.missions[i].nunits) {
            return i;
        }
    }
    return p->mission;
}

static void say(Planner *p, const char *message)
{
    snprintf(p->message, sizeof p->message, "%s", message);
}

static void button(Planner *p, float x, float y, float w, const char *label, Action action,
                   const char *command, int arg, bool lit)
{
    SDL_FRect box = {x, y, w, ROW + 2};
    color(p, lit ? 60 : 66, lit ? 120 : 70, lit ? 70 : 76);
    SDL_RenderFillRect(p->renderer, &box);
    color(p, 130, 134, 140);
    SDL_RenderRect(p->renderer, &box);
    color(p, 235, 235, 235);
    text(p, x + (w - 8 * (float)strlen(label)) / 2, y + 4, label);
    if (p->nbuttons < MAX_BUTTONS) {
        p->buttons[p->nbuttons++] = (Button){box, action, command, arg};
    }
}

static void side_color(Planner *p, int side)
{
    switch (side) {
    case 1: color(p, 70, 140, 235); break;
    case 3: color(p, 205, 60, 50); break;
    case 4:
    case 7: color(p, 60, 150, 70); break;
    default: color(p, 190, 190, 190);
    }
}

static void line(Planner *p, SDL_FPoint a, SDL_FPoint b, bool thick)
{
    SDL_RenderLine(p->renderer, a.x, a.y, b.x, b.y);
    if (thick) {
        SDL_RenderLine(p->renderer, a.x + 1, a.y, b.x + 1, b.y);
        SDL_RenderLine(p->renderer, a.x, a.y + 1, b.x, b.y + 1);
    }
}

static void draw_path(Planner *p, const PlanPath *path, bool selected)
{
    for (int i = 0; i + 1 < path->npoints; ++i) {
        const PlanWaypoint *a = &path->points[i], *b = a + 1;
        bool near_point = selected && (i == p->point || i + 1 == p->point);
        color(p, near_point ? 255 : selected ? 250 : 150, near_point ? 255 : selected ? 220 : 150,
              near_point ? 255 : selected ? 40 : 150);
        line(p, to_screen(p, a->x, a->z), to_screen(p, b->x, b->z), near_point);
    }
    for (int i = 0; i < path->npoints; ++i) {
        SDL_FPoint s = to_screen(p, path->points[i].x, path->points[i].z);
        for (int k = 0; k < 5; ++k) {
            float w = (float)(4 - k);
            if (selected) {
                color(p, i == p->point ? 255 : 250, i == p->point ? 40 : 220, 40);
            } else {
                color(p, 175, 175, 175);
            }
            SDL_RenderLine(p->renderer, s.x - w, s.y - (float)k, s.x + w, s.y - (float)k);
            SDL_RenderLine(p->renderer, s.x - w, s.y + (float)k, s.x + w, s.y + (float)k);
        }
        if (selected) {
            char label[8];
            snprintf(label, sizeof label, "%d", i + 1);
            color(p, 0, 0, 0);
            text(p, s.x + 8, s.y - 3, label);
            color(p, 255, 255, 255);
            text(p, s.x + 7, s.y - 4, label);
        }
    }
}

static bool overlap(const SDL_FRect *a, const SDL_FRect *b)
{
    return a->x < b->x + b->w && b->x < a->x + a->w && a->y < b->y + b->h && b->y < a->y + a->h;
}

/* Units on one airfield would hide each other: stack their chits and
   anchor each with a line, as the Mac map does. */
static void draw_chits(Planner *p)
{
    int count = SDL_min(mission(p)->nunits, (int)SDL_arraysize(p->chits));
    for (int i = 0; i < count; ++i) {
        const PlanUnit *u = &mission(p)->units[i];
        SDL_FPoint s = to_screen(p, u->x, u->z);
        SDL_FRect *box = &p->chits[i];
        *box = (SDL_FRect){s.x + 8, s.y - 24, 8 * (float)strlen(u->brain) + 8, 15};
        if (!visible(p, u)) {
            box->w = 0;
            continue;
        }
        for (int j = 0; j < i; ++j) {
            if (p->chits[j].w && overlap(box, &p->chits[j])) {
                box->y = p->chits[j].y + p->chits[j].h + 1;
                j = -1;
            }
        }
        color(p, 200, 200, 200);
        line(p, s, (SDL_FPoint){box->x, box->y + 7}, false);
    }
    for (int i = 0; i < count; ++i) {
        const PlanUnit *u = &mission(p)->units[i];
        const SDL_FRect *box = &p->chits[i];
        if (!box->w) {
            continue;
        }
        side_color(p, u->side);
        SDL_RenderFillRect(p->renderer, box);
        color(p, i == p->unit ? 255 : 20, i == p->unit ? 230 : 20, i == p->unit ? 40 : 20);
        SDL_RenderRect(p->renderer, box);
        color(p, 255, 255, 255);
        text(p, box->x + 4, box->y + 4, u->brain);
    }
}

static void draw_grid(Planner *p)
{
    static const int steps[] = {5, 10, 20, 40, 80};
    size_t i = 0;
    while (i + 1 < SDL_arraysize(steps) && steps[i] * MILE / p->scale < 60) {
        ++i;
    }
    double step = steps[i] * MILE, x, z, x1, z1;
    to_world(p, 0, 0, &x, &z1);
    to_world(p, map_width(p), map_height(p), &x1, &z);
    SDL_SetRenderDrawBlendMode(p->renderer, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(p->renderer, 255, 255, 255, 60);
    for (x = ceil(x / step) * step; x < x1; x += step) {
        float s = to_screen(p, x, 0).x;
        SDL_RenderLine(p->renderer, s, 0, s, map_height(p));
    }
    for (z = ceil(z / step) * step; z < z1; z += step) {
        float s = to_screen(p, 0, z).y;
        SDL_RenderLine(p->renderer, 0, s, map_width(p), s);
    }
    SDL_SetRenderDrawBlendMode(p->renderer, SDL_BLENDMODE_NONE);
    char label[32];
    snprintf(label, sizeof label, "Grid %d nm", steps[i]);
    color(p, 255, 255, 255);
    text(p, 8, map_height(p) - 14, label);
}

static void draw_point(Planner *p, const PlanPath *path, float x, float y)
{
    const PlanWaypoint *point = &path->points[p->point];
    char label[64];
    int32_t value;
    static const struct { const char *name, *command; int step; } steps[] = {
        {"Altitude", "alt", 100}, {"Speed", "vel", 10}, {"Targets", "targets", 1},
    };
    static const struct { const char *name, *command; } flags[] = {
        {"Follow", "TFR"}, {"Take off", "takeOff"}, {"Land", "land"},
    };
    snprintf(label, sizeof label, "Waypoint %d", p->point + 1);
    color(p, 255, 230, 40);
    text(p, x, y, label);
    y += ROW + 4;
    for (size_t i = 0; i < SDL_arraysize(steps); ++i, y += ROW + 6) {
        bool set = plan_get(&p->plan, point, steps[i].command, &value);
        if (!set) {
            snprintf(label, sizeof label, "%-9s as before", steps[i].name);
        } else if (i == 2) {
            snprintf(label, sizeof label, "%-9s %s", steps[i].name,
                     value >= 0 && value < (int)SDL_arraysize(target_names) ?
                     target_names[value] : "?");
        } else {
            snprintf(label, sizeof label, "%-9s %d %s", steps[i].name, (int)value,
                     i ? "kt" : "ft");
        }
        color(p, 225, 225, 225);
        text(p, x, y + 4, label);
        button(p, x + 184, y, 24, "-", DO_STEP, steps[i].command, -steps[i].step, false);
        button(p, x + 212, y, 24, "+", DO_STEP, steps[i].command, steps[i].step, false);
        if (set) {
            button(p, x + 240, y, 56, "clear", DO_TOGGLE, steps[i].command, 0, false);
        }
    }
    for (size_t i = 0; i < SDL_arraysize(flags); ++i) {
        button(p, x + 80 * (float)i, y, 76, flags[i].name, DO_TOGGLE, flags[i].command, 1,
               plan_get(&p->plan, point, flags[i].command, NULL));
    }
    button(p, x + 240, y, 76, "Delete", DO_DELETE, NULL, 0, false);
}

static void draw_panel(Planner *p)
{
    float x = map_width(p) + 12, y = 10;
    SDL_FRect panel = {map_width(p), 0, PANEL, map_height(p)};
    char label[128];
    color(p, 40, 43, 48);
    SDL_RenderFillRect(p->renderer, &panel);
    p->nbuttons = 0;

    button(p, x, y, 24, "<", DO_MISSION, NULL, -1, false);
    button(p, x + 28, y, 24, ">", DO_MISSION, NULL, 1, false);
    snprintf(label, sizeof label, "Mission %d of %d (%s)", p->mission + 1, p->limit,
             mission(p)->name);
    color(p, 255, 255, 255);
    text(p, x + 64, y + 4, label);
    y += 24;
    button(p, x, y, 72, "Save", DO_SAVE, NULL, 0, p->plan.modified);
    button(p, x + 78, y, 72, "Fly", DO_FLY, NULL, 0, false);
    button(p, x + 156, y, 88, "All units", DO_ENEMIES, NULL, 0, p->enemies);
    button(p, x + 250, y, 72, "Grid", DO_GRID, NULL, 0, p->grid);
    y += 30;

    const PlanUnit *u = unit(p);
    if (!u) {
        color(p, 200, 200, 200);
        text(p, x, y, "Click a unit on the map.");
        return;
    }
    snprintf(label, sizeof label, "%s  (%s)", u->brain, u->name);
    side_color(p, u->side);
    text(p, x, y, label);
    if (!u->pilot && !strcmp(u->brain, "a10")) {
        color(p, 200, 200, 200);
        text(p, x + 8 * (float)strlen(label) + 16, y, "no AI pilot");
    }
    y += ROW + 4;
    const PlanPath *path = path_of(p, u);
    if (!path) {
        color(p, 200, 200, 200);
        text(p, x, y, u->locked ? "This flight path cannot be edited." : "No flight path.");
        if (!u->locked && u->side == 1 && can_move(u)) {
            button(p, x, y + 18, 120, "New path", DO_NEW, NULL, 0, false);
        }
        return;
    }
    int users = plan_path_users(&p->plan, u->path);
    if (users > 1) {
        snprintf(label, sizeof label, "Path shared by %d units; edits affect one.", users);
        color(p, 170, 170, 170);
        text(p, x, y, label);
    }
    y += ROW;
    color(p, 150, 190, 230);
    text(p, x, y, " #   alt  vel    nm   ETA  actions");
    y += ROW;
    double distance = 0, seconds = 0;
    int32_t alt = 250, vel = 200; /* The Mac manual's defaults. */
    for (int i = 0; i < path->npoints && y < map_height(p) - 130; ++i, y += ROW) {
        const PlanWaypoint *point = &path->points[i];
        int32_t target = 0;
        if (i) {
            double leg = hypot(point->x - point[-1].x, point->z - point[-1].z);
            distance += leg;
            seconds += leg / MILE / SDL_max(vel, 1) * 3600;
        }
        plan_get(&p->plan, point, "alt", &alt);
        plan_get(&p->plan, point, "vel", &vel);
        bool aims = plan_get(&p->plan, point, "targets", &target);
        snprintf(label, sizeof label, "%2d %5d %4d %5.1f %2d:%02d  %s%s%s%s", i + 1, (int)alt,
                 (int)vel, distance / MILE, (int)seconds / 60, (int)seconds % 60,
                 plan_get(&p->plan, point, "TFR", NULL) ? "follow " : "",
                 plan_get(&p->plan, point, "takeOff", NULL) ? "take off " : "",
                 plan_get(&p->plan, point, "land", NULL) ? "land " : "",
                 aims && target > 0 && target < (int)SDL_arraysize(target_names) ?
                 target_names[target] : "");
        SDL_FRect row = {x - 4, y - 3, PANEL - 16, ROW};
        if (i == p->point) {
            color(p, 70, 80, 120);
            SDL_RenderFillRect(p->renderer, &row);
        }
        color(p, 225, 225, 225);
        text(p, x, y, label);
        if (p->nbuttons < MAX_BUTTONS) {
            p->buttons[p->nbuttons++] = (Button){row, DO_POINT, NULL, i};
        }
    }
    if (p->point >= 0 && p->point < path->npoints) {
        draw_point(p, path, x, map_height(p) - 112);
    }
}

static void draw(Planner *p)
{
    int w, h;
    SDL_GetCurrentRenderOutputSize(p->renderer, &w, &h);
    if (!p->map || w != p->width || h != p->height) {
        p->width = SDL_max(w, PANEL + 64);
        p->height = SDL_max(h, STATUS + 64);
        SDL_DestroyTexture(p->map);
        p->map = SDL_CreateTexture(p->renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_TARGET,
                                   (int)map_width(p), (int)map_height(p));
        p->map_stale = true;
    }
    if (p->map_stale) {
        draw_map(p);
    }
    color(p, 0, 0, 0);
    SDL_RenderClear(p->renderer);
    SDL_FRect area = {0, 0, map_width(p), map_height(p)};
    SDL_RenderTexture(p->renderer, p->map, NULL, &area);
    SDL_Rect clip = {0, 0, (int)area.w, (int)area.h};
    SDL_SetRenderClipRect(p->renderer, &clip);
    if (p->grid) {
        draw_grid(p);
    }
    const PlanPath *selected = path_of(p, unit(p));
    for (int i = 0; i < mission(p)->nunits; ++i) {
        const PlanUnit *u = &mission(p)->units[i];
        const PlanPath *path = path_of(p, u);
        if (path && path != selected && visible(p, u)) {
            draw_path(p, path, false);
        }
    }
    draw_chits(p);
    if (selected) {
        draw_path(p, selected, true);
    }
    SDL_SetRenderClipRect(p->renderer, NULL);
    draw_panel(p);
    color(p, 225, 225, 225);
    text(p, 8, map_height(p) + 6, p->message[0] ? p->message :
         "Drag a waypoint to move it. Shift+click adds one, Delete removes it. "
         "Wheel zooms, drag pans.");
}

static bool saved(Planner *p)
{
    bool ok = plan_save(&p->plan, p->output) == 0;
    snprintf(p->message, sizeof p->message, "%s %s", ok ? "Saved" : "Could not write",
             p->output);
    return ok;
}

/* The selected unit's own path, ready to change. */
static PlanPath *editable(Planner *p)
{
    PlanPath *path = p->unit < 0 ? NULL : plan_edit_path(&p->plan, p->mission, p->unit);
    if (path && unit(p)->side != 1 && !p->enemies) {
        return NULL;
    }
    return path;
}

/* Start new paths where a nearby friendly path takes off. */
static void new_path(Planner *p)
{
    PlanUnit *u = unit(p);
    double x = u->x, z = u->z, best = 5 * MILE;
    bool runway = false;
    for (int i = 0; i < mission(p)->nunits; ++i) {
        const PlanUnit *other = &mission(p)->units[i];
        const PlanPath *path = path_of(p, other);
        double away = hypot(other->x - u->x, other->z - u->z);
        if (path && other->side == u->side && away < best &&
            plan_get(&p->plan, &path->points[0], "takeOff", NULL)) {
            best = away;
            x = path->points[0].x;
            z = path->points[0].z;
            runway = true;
        }
    }
    PlanPath *path = plan_new_path(&p->plan, p->mission, p->unit, x, z);
    if (!path) {
        say(p, "Could not create a flight path.");
        return;
    }
    if (runway) {
        plan_set(&p->plan, path, 0, "takeOff", 0, 0);
    }
    plan_set(&p->plan, path, 0, "alt", 1, 800);
    plan_set(&p->plan, path, 0, "vel", 1, 280);
    p->point = 0;
    say(p, "Shift+click to add waypoints. End with Land so the aircraft taxies and returns.");
}

static void press(Planner *p, const Button *b)
{
    PlanPath *path;
    int32_t value = 0;
    p->message[0] = 0;
    switch (b->action) {
    case DO_MISSION:
        select_mission(p, step_mission(p, p->mission, b->arg));
        break;
    case DO_POINT:
        p->point = b->arg;
        break;
    case DO_STEP:
        path = editable(p);
        if (path) {
            bool targets = !strcmp(b->command, "targets");
            int limit = targets ? (int)SDL_arraysize(target_names) - 1 :
                        !strcmp(b->command, "alt") ? 40000 : 900;
            /* Continue from the value in force at this waypoint. */
            for (int i = 0; i <= p->point; ++i) {
                plan_get(&p->plan, &path->points[i], b->command, &value);
            }
            value = SDL_clamp(value + b->arg, 0, limit);
            plan_set(&p->plan, path, p->point, b->command, 1, value);
        }
        break;
    case DO_TOGGLE:
        path = editable(p);
        if (path && (!b->arg || plan_get(&p->plan, &path->points[p->point], b->command, NULL))) {
            plan_clear(&p->plan, path, p->point, b->command);
        } else if (path) {
            /* TFR carries an argument in the shipped scripts. */
            plan_set(&p->plan, path, p->point, b->command, !strcmp(b->command, "TFR"), 1);
        }
        break;
    case DO_NEW:
        new_path(p);
        break;
    case DO_DELETE:
        path = p->point >= 0 ? editable(p) : NULL;
        if (path && plan_delete(&p->plan, path, p->point) == 0) {
            p->point = SDL_min(p->point, path->npoints - 1);
        }
        break;
    case DO_SAVE:
        saved(p);
        break;
    case DO_FLY:
        if (saved(p)) {
            p->fly = true;
            p->running = false;
        }
        break;
    case DO_ENEMIES:
        p->enemies = !p->enemies;
        break;
    case DO_GRID:
        p->grid = !p->grid;
        break;
    default:
        break;
    }
}

static double leg_distance(SDL_FPoint a, SDL_FPoint b, float x, float y)
{
    double dx = b.x - a.x, dy = b.y - a.y, d = dx * dx + dy * dy;
    double t = d > 0 ? ((x - a.x) * dx + (y - a.y) * dy) / d : 0;
    t = SDL_clamp(t, 0, 1);
    return hypot(a.x + t * dx - x, a.y + t * dy - y);
}

static void add_waypoint(Planner *p, float sx, float sy)
{
    PlanPath *path = editable(p);
    if (!path) {
        say(p, "Select a friendly unit with a flight path first.");
        return;
    }
    /* On a leg: between its ends. Elsewhere: at the end, but ahead of a
       landing. Without its landing the aircraft would not taxi out. */
    int at = path->npoints;
    if (at > 1 && plan_get(&p->plan, &path->points[at - 1], "land", NULL)) {
        --at;
    }
    double best = 7;
    for (int i = 0; i + 1 < path->npoints; ++i) {
        double d = leg_distance(to_screen(p, path->points[i].x, path->points[i].z),
                                to_screen(p, path->points[i + 1].x, path->points[i + 1].z),
                                sx, sy);
        if (d < best) {
            best = d;
            at = i + 1;
        }
    }
    double x, z;
    to_world(p, sx, sy, &x, &z);
    if (plan_insert(&p->plan, path, at, x, z) == 0) {
        p->point = at;
    } else {
        say(p, "A path can have at most 20 waypoints.");
    }
}

static int point_at(const Planner *p, const PlanPath *path, float x, float y)
{
    int found = -1;
    double best = 9;
    for (int i = 0; path && i < path->npoints; ++i) {
        SDL_FPoint s = to_screen(p, path->points[i].x, path->points[i].z);
        double d = hypot(s.x - x, s.y - y);
        if (d < best) {
            best = d;
            found = i;
        }
    }
    return found;
}

static void mouse_down(Planner *p, float x, float y, bool shift)
{
    SDL_FPoint at = {x, y};
    p->press_x = x;
    p->press_y = y;
    p->moved = p->quit_asked = false;
    if (x >= map_width(p)) {
        for (int i = p->nbuttons - 1; i >= 0; --i) {
            if (SDL_PointInRectFloat(&at, &p->buttons[i].box)) {
                Button b = p->buttons[i];
                press(p, &b);
                return;
            }
        }
        return;
    }
    if (y >= map_height(p)) {
        return;
    }
    p->message[0] = 0;
    if (shift) {
        add_waypoint(p, x, y);
        return;
    }
    int point = point_at(p, path_of(p, unit(p)), x, y);
    if (point >= 0) {
        p->point = point;
        p->dragging = true;
        return;
    }
    int count = SDL_min(mission(p)->nunits, (int)SDL_arraysize(p->chits));
    for (int i = count - 1; i >= 0; --i) {
        if (p->chits[i].w && SDL_PointInRectFloat(&at, &p->chits[i])) {
            p->unit = i;
            p->point = -1;
            return;
        }
    }
    p->panning = true;
}

static void mouse_move(Planner *p, float x, float y, float dx, float dy)
{
    if (!p->moved && hypotf(x - p->press_x, y - p->press_y) < 4) {
        return; /* A click should not copy or shift a path. */
    }
    if (p->dragging) {
        PlanPath *path = editable(p);
        double wx, wz;
        to_world(p, x, y, &wx, &wz);
        if (path && p->point >= 0) {
            plan_move(&p->plan, path, p->point, wx, wz);
        }
    } else if (p->panning) {
        p->cx -= (p->moved ? dx : x - p->press_x) * p->scale;
        p->cz += (p->moved ? dy : y - p->press_y) * p->scale;
        p->map_stale = true;
    }
    p->moved = true;
}

static void zoom(Planner *p, float x, float y, double factor)
{
    double wx, wz, nx, nz;
    to_world(p, x, y, &wx, &wz);
    p->scale = SDL_clamp(p->scale * factor, 5.0, 40000.0);
    to_world(p, x, y, &nx, &nz);
    p->cx += wx - nx;
    p->cz += wz - nz;
    p->map_stale = true;
}

static void key_down(Planner *p, SDL_Keycode key, bool ctrl)
{
    Button b = {.arg = 0};
    switch (key) {
    case SDLK_PAGEUP: b.action = DO_MISSION; b.arg = -1; break;
    case SDLK_PAGEDOWN: b.action = DO_MISSION; b.arg = 1; break;
    case SDLK_DELETE:
    case SDLK_BACKSPACE: b.action = DO_DELETE; break;
    case SDLK_E: b.action = DO_ENEMIES; break;
    case SDLK_G: b.action = DO_GRID; break;
    case SDLK_F: b.action = DO_FLY; break;
    case SDLK_S: b.action = ctrl ? DO_SAVE : DO_NONE; break;
    case SDLK_HOME: frame_mission(p); return;
    case SDLK_PLUS:
    case SDLK_EQUALS: zoom(p, map_width(p) / 2, map_height(p) / 2, 0.8); return;
    case SDLK_MINUS: zoom(p, map_width(p) / 2, map_height(p) / 2, 1.25); return;
    case SDLK_TAB:
        for (int i = 1; i <= mission(p)->nunits; ++i) {
            int next = (p->unit + i + mission(p)->nunits) % mission(p)->nunits;
            if (visible(p, &mission(p)->units[next])) {
                p->unit = next;
                p->point = -1;
                break;
            }
        }
        return;
    default: return;
    }
    press(p, &b);
}

static void read_stick(Planner *p, const SDL_Event *event);

static void leave(Planner *p)
{
    if (p->plan.modified && !p->quit_asked) {
        p->quit_asked = true;
        say(p, "Unsaved changes. Save keeps them, leave again to discard them.");
        app_hooks.stay();
    } else {
        p->running = false;
    }
}

static void pad_down(Planner *p, int pressed)
{
    p->pad = true;
    switch (pressed) {
    case SDL_GAMEPAD_BUTTON_SOUTH: mouse_down(p, p->at_x, p->at_y, false); break;
    case SDL_GAMEPAD_BUTTON_NORTH:
        if (p->at_x < map_width(p) && p->at_y < map_height(p)) add_waypoint(p, p->at_x, p->at_y);
        break;
    case SDL_GAMEPAD_BUTTON_WEST: key_down(p, SDLK_DELETE, false); break;
    case SDL_GAMEPAD_BUTTON_EAST:
    case SDL_GAMEPAD_BUTTON_BACK: leave(p); break;
    case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: key_down(p, SDLK_PAGEUP, false); break;
    case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: key_down(p, SDLK_PAGEDOWN, false); break;
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: key_down(p, SDLK_TAB, false); break;
    default: break;
    }
}

static void handle(Planner *p, const SDL_Event *event)
{
    switch (event->type) {
    case SDL_EVENT_QUIT:
        leave(p);
        break;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        pad_down(p, event->gbutton.button);
        break;
    case SDL_EVENT_GAMEPAD_BUTTON_UP:
        p->dragging = p->panning = false;
        break;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:
        read_stick(p, event);
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
        if (event->button.button == SDL_BUTTON_LEFT) {
            mouse_down(p, event->button.x, event->button.y,
                       (SDL_GetModState() & SDL_KMOD_SHIFT) != 0);
        }
        break;
    case SDL_EVENT_MOUSE_BUTTON_UP:
        p->dragging = p->panning = false;
        break;
    case SDL_EVENT_MOUSE_MOTION:
        if (p->pad) SDL_ShowCursor();
        p->pad = false;
        p->at_x = event->motion.x;
        p->at_y = event->motion.y;
        mouse_move(p, event->motion.x, event->motion.y, event->motion.xrel, event->motion.yrel);
        break;
    case SDL_EVENT_MOUSE_WHEEL:
        if (event->wheel.mouse_x < map_width(p)) {
            zoom(p, event->wheel.mouse_x, event->wheel.mouse_y, pow(0.8, event->wheel.y));
        }
        break;
    case SDL_EVENT_KEY_DOWN:
        if (event->key.key == SDLK_ESCAPE) {
            if (!event->key.repeat) leave(p);
            break;
        }
        key_down(p, event->key.key, (event->key.mod & SDL_KMOD_CTRL) != 0);
        break;
    default:
        break;
    }
}

/* CubaModels.db -> CubaTerrain.db, germany.db -> terrainger.db */
static bool find_terrain(const char *file, char *out, size_t size)
{
    const char *base = strrchr(file, '/');
    base = base ? base + 1 : file;
    int dir = (int)(base - file);
    const char *models = strstr(base, "Models");
    if (models) {
        snprintf(out, size, "%.*sTerrain%s", (int)(models - file), file, models + 6);
        return true;
    }
    static const char *const mac[][2] = {
        {"germany.db", "terrainger.db"}, {"redflag.db", "terrainyum.db"}, {"qs.db", "terrainqs.db"},
    };
    for (size_t i = 0; i < SDL_arraysize(mac); ++i) {
        if (!strcmp(base, mac[i][0])) {
            snprintf(out, size, "%.*s%s", dir, file, mac[i][1]);
            return true;
        }
    }
    return false;
}

static int snapshot(Planner *p, const char *path)
{
    draw(p);
    SDL_Surface *surface = SDL_RenderReadPixels(p->renderer, NULL);
    bool ok = surface && SDL_SaveBMP(surface, path);
    SDL_DestroySurface(surface);
    if (!ok) {
        fprintf(stderr, "snapshot: %s\n", SDL_GetError());
    }
    return ok ? 0 : 1;
}

/* Scripted input for tests: click X Y, shift X Y, drag X Y X2 Y2, key NAME. */
static int replay(Planner *p, const char *path)
{
    FILE *fp = fopen(path, "r");
    char word[16], name[32];
    if (!fp) {
        fprintf(stderr, "cannot open %s\n", path);
        return -1;
    }
    int rc = 0;
    while (rc == 0 && p->running && fscanf(fp, "%15s", word) == 1) {
        float x, y, x2, y2;
        draw(p);
        if (!strcmp(word, "key") && fscanf(fp, "%31s", name) == 1) {
            key_down(p, SDL_GetKeyFromName(name), false);
        } else if ((!strcmp(word, "click") || !strcmp(word, "shift")) &&
                   fscanf(fp, "%f %f", &x, &y) == 2) {
            mouse_down(p, x, y, word[0] == 's');
        } else if (!strcmp(word, "drag") && fscanf(fp, "%f %f %f %f", &x, &y, &x2, &y2) == 4) {
            mouse_down(p, x, y, false);
            mouse_move(p, x2, y2, x2 - x, y2 - y);
        } else {
            fprintf(stderr, "bad input near %s\n", word);
            rc = -1;
        }
        p->dragging = p->panning = false;
    }
    fclose(fp);
    return rc;
}

static void read_stick(Planner *p, const SDL_Event *e)
{
    double value = e->gaxis.value / 32767.0;
    value = fabs(value) < 0.2 ? 0 : value;
    switch (e->gaxis.axis) {
    case SDL_GAMEPAD_AXIS_LEFTX: p->stick[0] = value; break;
    case SDL_GAMEPAD_AXIS_LEFTY: p->stick[1] = value; break;
    case SDL_GAMEPAD_AXIS_RIGHTX: p->stick[2] = value; break;
    case SDL_GAMEPAD_AXIS_RIGHTY: p->stick[3] = value; break;
    case SDL_GAMEPAD_AXIS_LEFT_TRIGGER: p->stick[4] = value; break;
    case SDL_GAMEPAD_AXIS_RIGHT_TRIGGER: p->stick[5] = value; break;
    default: break;
    }
}

/* Gamepad: the left stick moves a pointer, the right one the map. */
static void move_sticks(Planner *p)
{
    Uint64 now = SDL_GetTicks();
    double seconds = SDL_min(now - p->stick_time, 100) / 1000.0;
    double *s = p->stick;
    p->stick_time = now;
    if (s[0] != 0 || s[1] != 0) {
        double speed = 700 * seconds;
        float dx = (float)(s[0] * fabs(s[0]) * speed), dy = (float)(s[1] * fabs(s[1]) * speed);
        p->pad = true;
        p->at_x = SDL_clamp(p->at_x + dx, 0, (float)p->width - 1);
        p->at_y = SDL_clamp(p->at_y + dy, 0, (float)p->height - 1);
        mouse_move(p, p->at_x, p->at_y, dx, dy);
        SDL_HideCursor();
    }
    if (s[2] != 0 || s[3] != 0) {
        p->cx += s[2] * 500 * seconds * p->scale;
        p->cz -= s[3] * 500 * seconds * p->scale;
        p->map_stale = true;
    }
    if (s[4] != 0 || s[5] != 0)
        zoom(p, map_width(p) / 2, map_height(p) / 2, pow(4, (s[4] - s[5]) * seconds));
}

static void draw_pointer(Planner *p)
{
    if (!p->pad) return;
    for (int k = 0; k < 2; ++k) {
        float o = k ? 0 : 1;
        color(p, k ? 255 : 0, k ? 255 : 0, k ? 255 : 0);
        SDL_RenderLine(p->renderer, p->at_x - 9 + o, p->at_y + o, p->at_x + 9 + o, p->at_y + o);
        SDL_RenderLine(p->renderer, p->at_x + o, p->at_y - 9 + o, p->at_x + o, p->at_y + 9 + o);
    }
}

/* Draw in units of about one pixel of a 1024x640 window, so that the text can
 * be read on a large screen and in the headset. */
static void set_scale(Planner *p)
{
    int w, h;
    if (!SDL_GetRenderOutputSize(p->renderer, &w, &h) || w <= 0 || h <= 0) return;
    double part = app_hooks.large_text ? 0.6 : 1;
    double scale = floor(2 * SDL_min(w / (1024 * part), h / (640 * part))) / 2;
    if (scale < 1) scale = 1;
    SDL_SetRenderLogicalPresentation(p->renderer, (int)(w / scale), (int)(h / scale),
                                     SDL_LOGICAL_PRESENTATION_LETTERBOX);
}

int planner_run(SDL_Renderer *renderer, const struct planner_options *o)
{
    Planner state = {.unit = -1, .point = -1, .grid = true, .running = true,
                     .renderer = renderer, .enemies = o->all, .limit = o->limit,
                     .output = o->output ? o->output : "plan.db"};
    Planner *p = &state;
    const char *terrain = o->terrain;
    char guessed[4096];
    int rc = 0;
    if (plan_open(&p->plan, o->file) != 0) return -1;
    if (db_open(o->file, &p->db) != 0) {
        plan_close(&p->plan);
        return -1;
    }
    if (!terrain && find_terrain(o->file, guessed, sizeof guessed)) {
        terrain = guessed;
    }
    p->has_terrain = terrain && db_open(terrain, &p->terrain) == 0;
    int first = -1;
    p->limit = p->limit ? SDL_min(p->limit, p->plan.nmissions) : p->plan.nmissions;
    for (int i = 0; i < p->limit; ++i) {
        if (p->plan.missions[i].nunits &&
            (o->mission ? !strcmp(p->plan.missions[i].name, o->mission) ||
                          atoi(o->mission) == i + 1 : first < 0)) {
            first = i;
        }
    }
    if (first < 0) {
        fprintf(stderr, "no such mission: %s\n", o->mission ? o->mission : "(none has units)");
        rc = -1;
        goto done;
    }
    set_scale(p);
    SDL_GetCurrentRenderOutputSize(renderer, &p->width, &p->height);
    p->at_x = map_width(p) / 2;
    p->at_y = map_height(p) / 2;
    p->stick_time = SDL_GetTicks();
    select_mission(p, first);
    for (int i = 0; o->unit && i < mission(p)->nunits; ++i) {
        if (!strcmp(mission(p)->units[i].name, o->unit)) {
            p->unit = i;
        }
    }
    if (o->input && replay(p, o->input) != 0) rc = -1;
    if (o->snapshot && rc == 0 && snapshot(p, o->snapshot) != 0) rc = -1;
    if (!o->snapshot && !o->input) {
        app_hooks.free_stick = true;
        while (p->running) {
            SDL_Event event;
            set_scale(p);
            while (p->running && app_hooks.poll(&event)) {
                SDL_ConvertEventToRenderCoordinates(renderer, &event);
                handle(p, &event);
            }
            move_sticks(p);
            draw(p);
            draw_pointer(p);
            app_hooks.present(renderer);
        }
        app_hooks.free_stick = false;
        if (p->pad) SDL_ShowCursor();
    }
    if (rc == 0 && p->fly) rc = p->mission + 1;
done:
    free(p->tris);
    free(p->objects);
    SDL_DestroyTexture(p->map);
    db_close(&p->db);
    if (p->has_terrain) {
        db_close(&p->terrain);
    }
    plan_close(&p->plan);
    return rc;
}
