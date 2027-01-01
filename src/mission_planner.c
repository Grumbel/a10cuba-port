/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

/* Tactical Map: edit the flight paths of a mission, before flying it or while
   it runs. Modelled on the map of the Mac game A-10 Attack!. See
   docs/tactical-map.md and docs/live-map.md. */
#include "app_hooks.h"
#include "db_mesh.h"
#include "live_plan.h"
#include "mission_plan.h"
#include "planner.h"
#include "text.h"

#include <SDL3/SDL.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* In units that are a pixel in a window of 1280x800. */
enum { PANEL = 380, STATUS = 26, ROW = 20, BUTTON = 24, MAX_BUTTONS = 160 };
static const float TEXT = 14, SMALL = 12.5f;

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
    DO_SAVE, DO_FLY, DO_ENEMIES, DO_GRID, DO_FOLLOW,
    DO_PAUSE, DO_SPEED, DO_VIEW, DO_COCKPIT, DO_NEXT, DO_AUTOPILOT, DO_TAKE_OVER, DO_PICTURE,
    DO_RESTART, DO_END, DO_BRIEFING
} Action;

typedef struct {
    SDL_FRect box;
    Action action;
    const char *command;
    int arg;
} Button;

/* What a click on the map would take. */
typedef struct {
    enum { ON_NOTHING, ON_POINT, ON_UNIT } kind;
    int index;
} Target;

/* Where a unit has been while the map was open. */
enum { TRAIL = 60 };
typedef struct {
    uint32_t number;
    int count;                  /* of all places; the last TRAIL are kept */
    float x[TRAIL], z[TRAIL];
} Trail;

typedef struct {
    Plan plan;
    DbFile db, terrain;
    bool has_terrain;
    const char *output;
    int mission, unit, point;
    bool enemies, grid, quit_asked;
    int first, limit;           /* the missions on offer are from FIRST to below LIMIT */
    const char *kind;
    bool running, fly;

    /* Only while a mission runs. */
    const struct planner_live *live;
    struct live_plan now;
    uint32_t orders;            /* the count at which all of them are carried out */
    bool reported, edited, paused, follow;
    Action asked;               /* DO_RESTART or DO_END was pressed once */
    Uint64 step_time;
    uint32_t edited_unit;
    /* The simulator's picture of the selected unit, in a corner of the map. */
    bool inset, inset_high, chosen;     /* chosen: the view stays when the map closes */
    uint32_t looked_before, looking;    /* unit in view, 0: cockpit */
    int settle;                 /* steps until its camera has swung round */
    SDL_FRect inset_box;                /* empty while it is not shown */
    bool inset_held;
    float grab_x, grab_y;               /* the pointer in it */
    Uint64 inset_click;                 /* when it was clicked, or 0 */
    Trail trails[LIVE_UNIT_LIMIT];

    MapTri *tris;
    int ntris;
    MapObject *objects;
    int nobjects;

    SDL_Renderer *renderer;
    SDL_Texture *map;
    bool map_stale;
    float density;              /* pixels per unit */
    int width, height;          /* of the picture, in units */
    double cx, cz, scale;       /* centre, and world units per unit */

    /* The pointer, moved by the mouse or a gamepad. */
    bool pointing, pad;
    float at_x, at_y;
    float press_x, press_y;
    bool dragging, panning, moved, shift;
    Target pressed, hover;
    Button held;                /* repeats while it is held */
    Uint64 repeat_time;
    double stick[6];            /* left, right, triggers */
    Uint64 stick_time;

    /* Goals and briefing, in the upper left corner of the map. */
    char *briefing;
    char *(*find_briefing)(int mission);
    int briefing_offset, notes_first, notes_rows, notes_lines;
    float notes_scrolled;
    SDL_FRect notes_box;                /* empty while it is not shown */

    Button buttons[MAX_BUTTONS];
    int nbuttons;
    SDL_FRect chits[512];
    char message[160];
} Planner;

/* Where the player has put the picture: parts of the free width and height.
 * Kept until the program ends. */
static struct {
    bool set;
    float x, y;
} inset_place;

static bool briefing_hidden;            /* also kept */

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

/* What the simulator says about a unit, or null before a mission. */
static struct live_info *info_of(Planner *p, int index)
{
    return p->live && index >= 0 ? &p->now.units[index] : NULL;
}

static float map_width(const Planner *p)
{
    return (float)(p->width - PANEL);
}

static float map_height(const Planner *p)
{
    return (float)(p->height - STATUS);
}

static bool on_map(const Planner *p, float x, float y)
{
    SDL_FPoint at = {x, y};
    return x >= 0 && y >= 0 && x < map_width(p) && y < map_height(p) &&
           !(p->inset_box.w > 0 && SDL_PointInRectFloat(&at, &p->inset_box)) &&
           !(p->notes_box.w > 0 && SDL_PointInRectFloat(&at, &p->notes_box));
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

/* Text on one line; Y is its middle. */
static void text(Planner *p, float x, float y, const char *s)
{
    text_draw(p->renderer, x, y, TEXT, FONT_PLAIN, s);
}

static void text_right(Planner *p, float x, float y, const char *format, ...)
{
    char s[64];
    va_list args;
    va_start(args, format);
    vsnprintf(s, sizeof s, format, args);
    va_end(args);
    text(p, x - text_width(TEXT, FONT_PLAIN, s), y, s);
}

/* Over the map: with a dark edge, so that any ground will do. */
static void label(Planner *p, float x, float y, float size, const char *s, int r, int g, int b)
{
    color(p, 0, 0, 0);
    for (int i = 0; i < 4; ++i) {
        text_draw(p->renderer, x + (i & 1 ? 1 : -1), y + (i & 2 ? 1 : -1), size, FONT_BOLD, s);
    }
    color(p, r, g, b);
    text_draw(p->renderer, x, y, size, FONT_BOLD, s);
}

static const char *type_name(const char *brain)
{
    static const char *const names[][2] = {
        {"a10", "A-10"}, {"f15", "F-15"}, {"f16", "F-16"}, {"mig29", "MiG-29"}, {"su25", "Su-25"},
        {"b52", "B-52"}, {"c5", "C-5"}, {"an124", "An-124"}, {"b727", "727"}, {"m1", "M1"},
        {"m60", "M60"}, {"t62", "T-62"}, {"bmp2", "BMP-2"}, {"tornado", "Tornado"},
        {"mirage", "Mirage"}, {"cargo", "Cargo ship"}, {"sam", "SAM"}, {"aaa", "AAA"},
        {"rad", "Radar"}, {"oil", "Fuel tank"}, {"ff", "Frigate"}, {"cg", "Cruiser"},
    };
    for (size_t i = 0; i < SDL_arraysize(names); ++i) {
        if (!strcmp(brain, names[i][0])) {
            return names[i][1];
        }
    }
    return brain;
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
    /* The terrain ends somewhere, the ground of the simulator does not. */
    unsigned char ground[3];
    plan_ground(mission(p)->name, ground);
    color(p, ground[0], ground[1], ground[2]);
    SDL_RenderClear(p->renderer);
    double half_w = map_width(p) / 2 * p->scale, half_h = map_height(p) / 2 * p->scale;
    for (int i = 0; i < p->nobjects; ++i) {
        const MapObject *o = &p->objects[i];
        if (fabs(o->x - p->cx) > half_w + o->radius || fabs(o->z - p->cz) > half_h + o->radius ||
            o->radius * p->density < p->scale * 0.4) {
            continue;
        }
        for (int t = o->first; t < o->first + o->count; ++t) {
            const MapTri *tri = &p->tris[t];
            for (int k = 0; k < 3; ++k) {
                SDL_FPoint at = to_screen(p, tri->x[k], tri->z[k]);
                vertices[n].position = (SDL_FPoint){at.x * p->density, at.y * p->density};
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
/* Goals and briefing leave this much of the map free. */
static float notes_width(const Planner *p)
{
    return SDL_min(340, map_width(p) * 0.5f);
}

static void frame_mission(Planner *p)
{
    const float beside = p->briefing && !briefing_hidden ? notes_width(p) : 0;
    const float free_width = map_width(p) - beside;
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
    p->scale = fmax(5 * MILE, fmax((x1 - x0) / free_width, (z1 - z0) / map_height(p)) * 1.25 *
                              fmin(free_width, map_height(p))) /
               fmin(free_width, map_height(p));
    p->cx -= beside / 2 * p->scale;
    p->map_stale = true;
}

static int select_mission(Planner *p, int index)
{
    p->mission = index;
    p->unit = p->point = -1;
    SDL_free(p->briefing);
    p->briefing = p->find_briefing ? p->find_briefing(index + 1 + p->briefing_offset) : NULL;
    p->notes_first = 0;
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
    for (int i = from + delta; i >= p->first && i < p->limit; i += delta) {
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

static bool under_pointer(const Planner *p, const SDL_FRect *box)
{
    SDL_FPoint at = {p->at_x, p->at_y};
    return p->pointing && !p->dragging && !p->moved && SDL_PointInRectFloat(&at, box);
}

static void add_button(Planner *p, SDL_FRect box, Action action, const char *command, int arg)
{
    if (p->nbuttons < MAX_BUTTONS) {
        p->buttons[p->nbuttons++] = (Button){box, action, command, arg};
    }
}

static void button(Planner *p, float x, float y, float w, const char *name, Action action,
                   const char *command, int arg, bool lit)
{
    SDL_FRect box = {x, y, w, BUTTON};
    bool hot = under_pointer(p, &box);
    int light = hot ? 28 : 0;
    color(p, (lit ? 50 : 66) + light, (lit ? 120 : 70) + light, (lit ? 60 : 76) + light);
    SDL_RenderFillRect(p->renderer, &box);
    color(p, hot ? 255 : 130, hot ? 255 : 134, hot ? 255 : 140);
    SDL_RenderRect(p->renderer, &box);
    color(p, 240, 240, 240);
    text(p, x + (w - text_width(TEXT, FONT_PLAIN, name)) / 2, y + BUTTON / 2.0f, name);
    add_button(p, box, action, command, arg);
}

static void side_color(Planner *p, int side)
{
    switch (side) {
    case 1: color(p, 40, 100, 200); break;
    case 3: color(p, 185, 45, 38); break;
    case 4:
    case 7: color(p, 40, 125, 52); break;
    default: color(p, 110, 110, 110);
    }
}

static void line(Planner *p, SDL_FPoint a, SDL_FPoint b, float width)
{
    float dx = b.x - a.x, dy = b.y - a.y, d = hypotf(dx, dy);
    SDL_Vertex v[4];
    static const int corners[] = {0, 1, 2, 2, 1, 3};
    SDL_FColor c;
    if (d <= 0) {
        return;
    }
    SDL_GetRenderDrawColorFloat(p->renderer, &c.r, &c.g, &c.b, &c.a);
    dx *= width / 2 / d;
    dy *= width / 2 / d;
    for (int i = 0; i < 4; ++i) {
        SDL_FPoint end = i < 2 ? a : b;
        float side = i & 1 ? 1 : -1;
        v[i] = (SDL_Vertex){.position = {end.x - side * dy, end.y + side * dx}, .color = c};
    }
    SDL_RenderGeometry(p->renderer, NULL, v, 4, corners, 6);
}

static void triangle(Planner *p, SDL_FPoint a, SDL_FPoint b, SDL_FPoint c)
{
    SDL_Vertex v[3] = {{.position = a}, {.position = b}, {.position = c}};
    for (int i = 0; i < 3; ++i) {
        SDL_FColor *f = &v[i].color;
        SDL_GetRenderDrawColorFloat(p->renderer, &f->r, &f->g, &f->b, &f->a);
    }
    SDL_RenderGeometry(p->renderer, NULL, v, 3, NULL, 0);
}

static void diamond(Planner *p, SDL_FPoint s, float size)
{
    SDL_FPoint left = {s.x - size, s.y}, right = {s.x + size, s.y};
    triangle(p, left, (SDL_FPoint){s.x, s.y - size}, right);
    triangle(p, left, right, (SDL_FPoint){s.x, s.y + size});
}

static void ring(Planner *p, SDL_FPoint s, float radius)
{
    SDL_FPoint last = {s.x + radius, s.y};
    for (int i = 1; i <= 24; ++i) {
        float a = (float)i * SDL_PI_F / 12;
        SDL_FPoint next = {s.x + radius * SDL_cosf(a), s.y + radius * SDL_sinf(a)};
        line(p, last, next, 2);
        last = next;
    }
}

typedef enum { PATH_OTHER, PATH_HOVERED, PATH_SELECTED } PathLook;

static void draw_path(Planner *p, const PlanPath *path, PathLook look, int current)
{
    bool selected = look == PATH_SELECTED;
    for (int i = 0; i + 1 < path->npoints; ++i) {
        const PlanWaypoint *a = &path->points[i], *b = a + 1;
        SDL_FPoint from = to_screen(p, a->x, a->z), to = to_screen(p, b->x, b->z);
        bool near_point = selected && (i == p->point || i + 1 == p->point);
        if (look != PATH_OTHER) {
            color(p, 0, 0, 0);
            line(p, from, to, 4);
        }
        if (near_point || look == PATH_HOVERED) color(p, 255, 255, 255);
        else if (selected) color(p, 250, 220, 40);
        else color(p, 165, 165, 165);
        line(p, from, to, look == PATH_OTHER ? 1.2f : 2.2f);
    }
    for (int i = 0; i < path->npoints; ++i) {
        SDL_FPoint s = to_screen(p, path->points[i].x, path->points[i].z);
        bool chosen = selected && i == p->point;
        if (selected) {
            color(p, 0, 0, 0);
            diamond(p, s, chosen ? 9.5f : 7.5f);
        }
        if (chosen) color(p, 255, 60, 50);
        else if (selected) color(p, 250, 220, 40);
        else if (look == PATH_HOVERED) color(p, 255, 255, 255);
        else color(p, 175, 175, 175);
        diamond(p, s, chosen ? 8 : selected ? 6 : 4);
        if (selected) {
            char number[8];
            snprintf(number, sizeof number, "%d", i + 1);
            label(p, s.x + 11, s.y - 9, TEXT, number, 255, 255, 255);
        }
        if (selected && i + 1 == current) {
            color(p, 120, 255, 120);
            ring(p, s, 12);
        }
    }
}

static bool overlap(const SDL_FRect *a, const SDL_FRect *b)
{
    return a->x < b->x + b->w && b->x < a->x + a->w && a->y < b->y + b->h && b->y < a->y + a->h;
}

static bool is_player(Planner *p, int index)
{
    const struct live_info *info = info_of(p, index);
    return info && (info->flags & LIVE_PLAYER);
}

static const char *chit_text(Planner *p, int index)
{
    return is_player(p, index) ? "You" : type_name(mission(p)->units[index].brain);
}

static void draw_trails(Planner *p)
{
    SDL_SetRenderDrawBlendMode(p->renderer, SDL_BLENDMODE_BLEND);
    for (int i = 0; i < mission(p)->nunits && i < LIVE_UNIT_LIMIT; ++i) {
        const PlanUnit *u = &mission(p)->units[i];
        const Trail *trail = NULL;
        for (int k = 0; k < LIVE_UNIT_LIMIT && p->trails[k].number; ++k)
            if (p->trails[k].number == p->now.units[i].number) trail = &p->trails[k];
        if (!trail) continue;
        SDL_FPoint last = to_screen(p, u->x, u->z);
        for (int k = 1; k <= TRAIL && k <= trail->count; ++k) {
            int at = (trail->count - k) % TRAIL;
            SDL_FPoint next = to_screen(p, trail->x[at], trail->z[at]);
            Uint8 alpha = (Uint8)(230 * (TRAIL + 1 - k) / (TRAIL + 1));
            if (u->side == 3) SDL_SetRenderDrawColor(p->renderer, 255, 120, 100, alpha);
            else SDL_SetRenderDrawColor(p->renderer, 150, 220, 255, alpha);
            line(p, last, next, i == p->unit ? 4 : 2.5f);
            last = next;
        }
    }
    SDL_SetRenderDrawBlendMode(p->renderer, SDL_BLENDMODE_NONE);
}

/* Units on one airfield would hide each other: stack their chits and
   anchor each with a line, as the Mac map does. */
static void place_chits(Planner *p)
{
    int count = SDL_min(mission(p)->nunits, (int)SDL_arraysize(p->chits));
    for (int i = 0; i < count; ++i) {
        const PlanUnit *u = &mission(p)->units[i];
        SDL_FPoint s = to_screen(p, u->x, u->z);
        SDL_FRect *box = &p->chits[i];
        *box = (SDL_FRect){s.x + 12, s.y - 30, text_width(SMALL, FONT_BOLD, chit_text(p, i)) + 10,
                           18};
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
    }
}

/* Where the unit is, and in flight where it points. */
static void draw_place(Planner *p, int index)
{
    const PlanUnit *u = &mission(p)->units[index];
    const struct live_info *info = info_of(p, index);
    SDL_FPoint s = to_screen(p, u->x, u->z);
    double d = info ? hypot(info->ahead_x, info->ahead_z) : 0;
    if (!info || !info->knots || d < 0.01) {
        SDL_FRect dot = {s.x - 3, s.y - 3, 6, 6}, edge = {s.x - 4, s.y - 4, 8, 8};
        color(p, 0, 0, 0);
        SDL_RenderFillRect(p->renderer, &edge);
        color(p, 235, 235, 235);
        SDL_RenderFillRect(p->renderer, &dot);
        return;
    }
    float x = (float)(info->ahead_x / d), y = (float)(-info->ahead_z / d);
    for (int k = 1; k >= 0; --k) {
        float size = k ? 12 : 9;
        SDL_FPoint nose = {s.x + x * size, s.y + y * size};
        SDL_FPoint left = {s.x - (x + 0.8f * y) * size * 0.75f, s.y - (y - 0.8f * x) * size * 0.75f};
        SDL_FPoint right = {s.x - (x - 0.8f * y) * size * 0.75f,
                            s.y - (y + 0.8f * x) * size * 0.75f};
        if (k) color(p, 0, 0, 0);
        else if (is_player(p, index)) color(p, 120, 255, 120);
        else color(p, 245, 245, 245);
        triangle(p, nose, left, right);
    }
}

static void draw_chits(Planner *p)
{
    int count = SDL_min(mission(p)->nunits, (int)SDL_arraysize(p->chits));
    for (int i = 0; i < count; ++i) {
        const SDL_FRect *box = &p->chits[i];
        if (box->w) {
            const PlanUnit *u = &mission(p)->units[i];
            color(p, 220, 220, 220);
            line(p, to_screen(p, u->x, u->z), (SDL_FPoint){box->x, box->y + box->h / 2}, 1);
            draw_place(p, i);
        }
    }
    for (int i = 0; i < count; ++i) {
        SDL_FRect box = p->chits[i];
        bool hot = p->hover.kind == ON_UNIT && p->hover.index == i;
        if (!box.w) {
            continue;
        }
        if (hot || i == p->unit) {
            SDL_FRect edge = {box.x - 2, box.y - 2, box.w + 4, box.h + 4};
            color(p, 255, hot ? 255 : 225, hot ? 255 : 40);
            SDL_RenderFillRect(p->renderer, &edge);
        }
        side_color(p, mission(p)->units[i].side);
        SDL_RenderFillRect(p->renderer, &box);
        color(p, 255, 255, 255);
        text_draw(p->renderer, box.x + 5, box.y + box.h / 2, SMALL, FONT_BOLD, chit_text(p, i));
    }
}

static void draw_grid(Planner *p)
{
    static const int steps[] = {1, 5, 10, 20, 40, 80};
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
    char size[32];
    snprintf(size, sizeof size, "Grid %d nm", steps[i]);
    label(p, 8, map_height(p) - 14, SMALL, size, 255, 255, 255);
}

static double leg_distance(SDL_FPoint a, SDL_FPoint b, float x, float y)
{
    double dx = b.x - a.x, dy = b.y - a.y, d = dx * dx + dy * dy;
    double t = d > 0 ? ((x - a.x) * dx + (y - a.y) * dy) / d : 0;
    t = SDL_clamp(t, 0, 1);
    return hypot(a.x + t * dx - x, a.y + t * dy - y);
}

/* Where a new waypoint at this place would go into the path. */
static int insertion(const Planner *p, const PlanPath *path, float sx, float sy)
{
    /* On a leg: between its ends. Elsewhere: at the end, but ahead of a
       landing. Without its landing the aircraft would not taxi out. */
    int at = path->npoints;
    if (at > 1 && plan_get(&p->plan, &path->points[at - 1], "land", NULL)) {
        --at;
    }
    double best = p->pad ? 14 : 9;
    for (int i = 0; i + 1 < path->npoints; ++i) {
        double d = leg_distance(to_screen(p, path->points[i].x, path->points[i].z),
                                to_screen(p, path->points[i + 1].x, path->points[i + 1].z),
                                sx, sy);
        if (d < best) {
            best = d;
            at = i + 1;
        }
    }
    return at;
}

/* The selected path's waypoint, the unit, or the unit whose path is near. A
   stick is less exact than a mouse. */
static Target target_at(Planner *p, float x, float y)
{
    const double reach = p->pad ? 24 : 14;
    const PlanPath *path = path_of(p, unit(p));
    SDL_FPoint at = {x, y};
    Target found = {ON_NOTHING, -1};
    double best = reach;
    if (!on_map(p, x, y)) {
        return found;
    }
    for (int i = 0; path && i < path->npoints; ++i) {
        SDL_FPoint s = to_screen(p, path->points[i].x, path->points[i].z);
        double d = hypot(s.x - x, s.y - y);
        if (d < best) {
            best = d;
            found = (Target){ON_POINT, i};
        }
    }
    if (found.kind == ON_POINT && best < 8) {
        return found;
    }
    int count = SDL_min(mission(p)->nunits, (int)SDL_arraysize(p->chits));
    for (int i = count - 1; i >= 0; --i) {
        const SDL_FRect *box = &p->chits[i];
        const PlanUnit *u = &mission(p)->units[i];
        if (!box->w) {
            continue;
        }
        SDL_FPoint s = to_screen(p, u->x, u->z);
        double dx = SDL_max(SDL_max(box->x - x, x - box->x - box->w), 0);
        double dy = SDL_max(SDL_max(box->y - y, y - box->y - box->h), 0);
        double d = SDL_PointInRectFloat(&at, box) ? 0 : SDL_min(hypot(dx, dy) + 1,
                                                                hypot(s.x - x, s.y - y));
        if (d < best) {
            best = d;
            found = (Target){ON_UNIT, i};
        }
    }
    if (found.kind != ON_NOTHING) {
        return found;
    }
    best = p->pad ? 12 : 7;
    for (int i = 0; i < count; ++i) {
        const PlanPath *other = path_of(p, &mission(p)->units[i]);
        if (i == p->unit || !p->chits[i].w || !other || other == path) {
            continue;
        }
        for (int k = 0; k + 1 < other->npoints; ++k) {
            double d = leg_distance(to_screen(p, other->points[k].x, other->points[k].z),
                                    to_screen(p, other->points[k + 1].x, other->points[k + 1].z),
                                    x, y);
            if (d < best) {
                best = d;
                found = (Target){ON_UNIT, i};
            }
        }
    }
    return found;
}

static void describe_unit(Planner *p, int index, char *out, size_t size)
{
    const PlanUnit *u = &mission(p)->units[index];
    const struct live_info *info = info_of(p, index);
    if (!info) {
        snprintf(out, size, "%s (%s)", type_name(u->brain), u->name);
        return;
    }
    double heading = atan2(info->ahead_x, info->ahead_z) * 180 / SDL_PI_D;
    snprintf(out, size, "%s: %d ft, %d kt, heading %03d\u00b0", type_name(u->brain),
             (int)(u->y / 10), info->knots, ((int)lround(heading) + 360) % 360);
}

static void describe_point(Planner *p, const PlanPath *path, int index, char *out, size_t size)
{
    int32_t alt, vel;
    size_t n = (size_t)snprintf(out, size, "Waypoint %d", index + 1);
    if (plan_get(&p->plan, &path->points[index], "alt", &alt)) {
        n += (size_t)snprintf(out + n, size - n, ", %d ft", (int)alt);
    }
    if (plan_get(&p->plan, &path->points[index], "vel", &vel)) {
        snprintf(out + n, size - n, ", %d kt", (int)vel);
    }
}

/* Say what is under the pointer, beside it. */
static void draw_hint(Planner *p)
{
    char hint[96];
    const PlanPath *path = path_of(p, unit(p));
    SDL_FPoint s = {p->at_x, p->at_y};
    if (!p->pointing || !on_map(p, s.x, s.y)) {
        return;
    }
    if (p->dragging || p->hover.kind == ON_POINT) {
        int i = p->dragging ? p->point : p->hover.index;
        if (!path || i < 0 || i >= path->npoints) {
            return;
        }
        s = to_screen(p, path->points[i].x, path->points[i].z);
        color(p, 255, 255, 255);
        ring(p, s, 14);
        describe_point(p, path, i, hint, sizeof hint);
    } else if (p->hover.kind == ON_UNIT) {
        describe_unit(p, p->hover.index, hint, sizeof hint);
    } else {
        return;
    }
    float w = text_width(TEXT, FONT_PLAIN, hint) + 14;
    SDL_FRect box = {s.x + 18, s.y + 16, w, 22};
    if (box.x + w > map_width(p)) box.x = s.x - 18 - w;
    if (box.y + box.h > map_height(p)) box.y = s.y - 16 - box.h;
    color(p, 20, 22, 25);
    SDL_RenderFillRect(p->renderer, &box);
    color(p, 200, 200, 200);
    SDL_RenderRect(p->renderer, &box);
    color(p, 255, 255, 255);
    text(p, box.x + 7, box.y + box.h / 2, hint);
}

static bool may_edit(Planner *p)
{
    const PlanUnit *u = unit(p);
    const struct live_info *info = info_of(p, p->unit);
    if (!u || u->locked) {
        return false;
    }
    return info ? (info->flags & LIVE_EDITABLE) != 0 : u->side == 1 || p->enemies;
}

/* The picture lies where the player has put it, else in the lower right corner,
   or above if the unit is there. */
static void place_inset(Planner *p)
{
    SDL_Texture *picture = p->inset && p->live && unit(p) ? p->live->picture() : NULL;
    p->inset_box = (SDL_FRect){0};
    if (!picture) return;
    float w = SDL_clamp(map_width(p) * 0.36f, 200, 520), h = w * (float)picture->h / (float)picture->w;
    SDL_FRect box = {map_width(p) - w - 10, 0, w, h + ROW};
    SDL_FPoint s = to_screen(p, unit(p)->x, unit(p)->z);
    if (inset_place.set) {
        box.x = 2 + inset_place.x * (map_width(p) - w - 4);
        box.y = 2 + inset_place.y * (map_height(p) - box.h - 4);
        if (map_width(p) > w + 4 && map_height(p) > box.h + 4) p->inset_box = box;
        return;
    }
    if (s.x > box.x - 30) {
        if (p->inset_high && s.y < box.h + 40) p->inset_high = false;
        else if (!p->inset_high && s.y > map_height(p) - box.h - 40) p->inset_high = true;
    }
    box.y = p->inset_high ? 10 : map_height(p) - box.h - 10;
    if (box.x > 0 && box.h < map_height(p) - 20) p->inset_box = box;
}

static void draw_inset(Planner *p)
{
    SDL_FRect box = p->inset_box;
    const struct live_info *info = info_of(p, p->unit);
    char title[96];
    if (box.w <= 0 || !info) return;
    SDL_FRect edge = {box.x - 2, box.y - 2, box.w + 4, box.h + 4};
    bool hot = under_pointer(p, &box);
    color(p, 255, hot ? 255 : 225, hot ? 255 : 40);     /* like the selected chit */
    SDL_RenderFillRect(p->renderer, &edge);
    side_color(p, unit(p)->side);
    SDL_RenderFillRect(p->renderer, &box);
    describe_unit(p, p->unit, title, sizeof title);
    if (text_width(SMALL, FONT_BOLD, title) > box.w - 12) title[strcspn(title, ":")] = 0;
    color(p, 255, 255, 255);
    text_draw(p->renderer, box.x + 6, box.y + ROW / 2.0f, SMALL, FONT_BOLD, title);
    SDL_FRect picture = {box.x, box.y + ROW, box.w, box.h - ROW};
    if (p->looking == (info->flags & LIVE_PLAYER ? 0 : info->number)) {
        SDL_RenderTexture(p->renderer, p->live->picture(), NULL, &picture);
    } else {
        color(p, 20, 22, 25);
        SDL_RenderFillRect(p->renderer, &picture);
        color(p, 160, 160, 160);
        text(p, picture.x + 12, picture.y + picture.h / 2, "This unit cannot be shown.");
    }
}

enum { NOTES_LINE = 17, NOTES_EDGE = 10 };

static void place_notes(Planner *p)
{
    const int goals = p->live ? p->now.ngoals : 0;
    const bool open = p->briefing && !briefing_hidden;
    const float width = notes_width(p) - 20;
    p->notes_box = (SDL_FRect){0};
    if (!open && !goals) return;
    float top = 2 * NOTES_EDGE + (goals ? (float)(goals + 1) * NOTES_LINE : 0);
    p->notes_lines = p->notes_rows = 0;
    if (open) {
        if (goals) top += NOTES_EDGE;
        p->notes_lines = text_wrap(p->renderer, p->briefing, 0, 0, width - 2 * NOTES_EDGE, SMALL,
                                   NOTES_LINE, 0, 0);
        p->notes_rows = SDL_clamp((int)((map_height(p) - 20 - top) / NOTES_LINE), 1, p->notes_lines);
    }
    p->notes_first = SDL_clamp(p->notes_first, 0, p->notes_lines - p->notes_rows);
    p->notes_box = (SDL_FRect){10, 10, width, top + (float)p->notes_rows * NOTES_LINE};
}

static void draw_goals(Planner *p, float x, float y, float right)
{
    const struct mission_goal *goals = p->now.goals;
    char s[64];
    int total, done = mission_goals_done(goals, p->now.ngoals, &total);
    if (p->now.result > 0) done = total;
    bool first = true;
    snprintf(s, sizeof s, "Mission goals: %d of %d accomplished", done, total);
    if (total && done == total) color(p, 120, 230, 120);
    else color(p, 255, 255, 255);
    text_draw(p->renderer, x, y, TEXT, FONT_BOLD, s);
    for (int i = 0; i < p->now.ngoals; ++i) {
        const struct mission_goal *g = &goals[i];
        const bool limit = g->kind == GOAL_LIMIT, met = mission_goal_done(g);
        y += NOTES_LINE;
        if (limit && g->done > 0) color(p, 255, met ? 110 : 190, 90);
        else if (limit) color(p, 170, 175, 180);
        else if (met) color(p, 120, 230, 120);
        else color(p, 235, 235, 235);
        if (!limit) {
            SDL_FRect box = {x, y - 5, 10, 10};
            SDL_RenderRect(p->renderer, &box);
            box = (SDL_FRect){x + 2, y - 3, 6, 6};
            if (met) SDL_RenderFillRect(p->renderer, &box);
        }
        snprintf(s, sizeof s, "%s%s", g->kind == GOAL_EITHER && !first ? "or: " : "", g->name);
        text_draw(p->renderer, x + 16, y, SMALL, FONT_PLAIN, s);
        if (!limit) snprintf(s, sizeof s, "%d of %d", g->done, g->needed);
        else if (g->needed) snprintf(s, sizeof s, "%d, lost at %d", g->done, g->needed);
        else snprintf(s, sizeof s, "%d", g->done);
        text_draw(p->renderer, right - text_width(SMALL, FONT_PLAIN, s), y, SMALL, FONT_PLAIN, s);
        first = false;
    }
}

static void draw_notes(Planner *p)
{
    const SDL_FRect box = p->notes_box;
    float x = box.x + NOTES_EDGE, y = box.y + NOTES_EDGE + NOTES_LINE / 2.0f;
    if (box.w <= 0) return;
    SDL_SetRenderDrawBlendMode(p->renderer, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(p->renderer, 24, 26, 30, 225);
    SDL_RenderFillRect(p->renderer, &box);
    SDL_SetRenderDrawBlendMode(p->renderer, SDL_BLENDMODE_NONE);
    color(p, 130, 134, 140);
    SDL_RenderRect(p->renderer, &box);
    if (p->live && p->now.ngoals) {
        draw_goals(p, x, y, box.x + box.w - NOTES_EDGE);
        y += (float)(p->now.ngoals + 1) * NOTES_LINE + NOTES_EDGE;
    }
    if (!p->notes_rows) return;
    color(p, 225, 228, 232);
    text_wrap(p->renderer, p->briefing, x, y, box.w - 2 * NOTES_EDGE, SMALL, NOTES_LINE,
              p->notes_first, p->notes_rows);
    if (p->notes_rows < p->notes_lines) {
        float high = (float)p->notes_rows * NOTES_LINE, part = high / (float)p->notes_lines;
        SDL_FRect bar = {box.x + box.w - 6, y - NOTES_LINE / 2.0f + part * (float)p->notes_first, 3,
                         part * (float)p->notes_rows};
        color(p, 130, 134, 140);
        SDL_RenderFillRect(p->renderer, &bar);
    }
}

/* Returns false if the pointer is not over a briefing. */
static bool scroll_notes(Planner *p, float x, float y, float lines)
{
    SDL_FPoint at = {x, y};
    if (p->notes_box.w <= 0 || !SDL_PointInRectFloat(&at, &p->notes_box)) return false;
    p->notes_scrolled += lines;
    p->notes_first += (int)p->notes_scrolled;
    p->notes_scrolled -= (float)(int)p->notes_scrolled;
    return true;
}

/* With Shift held: the waypoint that a click would add. */
static void draw_addition(Planner *p)
{
    const PlanPath *path = path_of(p, unit(p));
    if (!p->shift || !p->pointing || !path || !may_edit(p) || !on_map(p, p->at_x, p->at_y) ||
        path->npoints >= PLAN_EDIT_WAYPOINTS) {
        return;
    }
    int at = insertion(p, path, p->at_x, p->at_y);
    SDL_FPoint s = {p->at_x, p->at_y};
    color(p, 255, 255, 255);
    for (int i = at - 1; i <= at; ++i) {
        if (i >= 0 && i < path->npoints) {
            line(p, to_screen(p, path->points[i].x, path->points[i].z), s, 1.5f);
        }
    }
    diamond(p, s, 6);
}

static void draw_point(Planner *p, const PlanPath *path, float x, float y)
{
    const PlanWaypoint *point = &path->points[p->point];
    const float right = map_width(p) + PANEL - 14;
    char value_text[64];
    int32_t value;
    bool edit = may_edit(p);
    static const struct { const char *name, *command; int step; } steps[] = {
        {"Altitude", "alt", 100}, {"Speed", "vel", 10}, {"Targets", "targets", 1},
    };
    static const struct { const char *name, *command; } flags[] = {
        {"Low", "TFR"}, {"Take off", "takeOff"}, {"Land", "land"},
    };
    snprintf(value_text, sizeof value_text, "Waypoint %d", p->point + 1);
    color(p, 255, 230, 40);
    text_draw(p->renderer, x, y + 8, TEXT, FONT_BOLD, value_text);
    y += ROW + 4;
    for (size_t i = 0; i < SDL_arraysize(steps); ++i, y += BUTTON + 4) {
        bool set = plan_get(&p->plan, point, steps[i].command, &value);
        if (!set) {
            snprintf(value_text, sizeof value_text, "as before");
        } else if (i == 2) {
            snprintf(value_text, sizeof value_text, "%s",
                     value >= 0 && value < (int)SDL_arraysize(target_names) ?
                     target_names[value] : "?");
        } else {
            snprintf(value_text, sizeof value_text, "%d %s", (int)value, i ? "kt" : "ft");
        }
        color(p, 170, 175, 180);
        text(p, x, y + BUTTON / 2.0f, steps[i].name);
        color(p, set ? 255 : 170, set ? 255 : 175, set ? 255 : 180);
        text(p, x + 76, y + BUTTON / 2.0f, value_text);
        if (!edit) continue;
        button(p, right - 142, y, 34, "\u2013", DO_STEP, steps[i].command, -steps[i].step, false);
        button(p, right - 104, y, 34, "+", DO_STEP, steps[i].command, steps[i].step, false);
        if (set) {
            button(p, right - 62, y, 62, "Clear", DO_TOGGLE, steps[i].command, 0, false);
        }
    }
    for (size_t i = 0; edit && i < SDL_arraysize(flags); ++i) {
        button(p, x + 88 * (float)i, y, 84, flags[i].name, DO_TOGGLE, flags[i].command, 1,
               plan_get(&p->plan, point, flags[i].command, NULL));
    }
    if (edit) button(p, right - 80, y, 80, "Delete", DO_DELETE, NULL, 0, false);
}

/* The waypoints with distance and time, in flight from the aircraft on. */
static float draw_table(Planner *p, const PlanPath *path, float x, float y, float bottom)
{
    const PlanUnit *u = unit(p);
    const struct live_info *info = info_of(p, p->unit);
    double distance = 0, seconds = 0;
    int32_t alt = 250, vel = 200; /* The Mac manual's defaults. */
    int rows = (int)((bottom - y) / ROW) - 1, first = 0;
    /* Keep the selected or the current waypoint in sight. */
    int wanted = p->point >= 0 ? p->point : info ? info->current - 1 : 0;
    if (rows < path->npoints) first = SDL_clamp(wanted - rows / 2, 0, path->npoints - rows);
    color(p, 150, 190, 230);
    text(p, x, y + 10, "#");
    text_right(p, x + 70, y + 10, "alt");
    text_right(p, x + 120, y + 10, "speed");
    text_right(p, x + 164, y + 10, "nm");
    text_right(p, x + 214, y + 10, "time");
    y += ROW;
    for (int i = 0; i < path->npoints; ++i) {
        const PlanWaypoint *point = &path->points[i];
        int32_t target = 0;
        char actions[80];
        bool ahead = !info || (info->current && i + 1 >= info->current);
        double from_x = i ? point[-1].x : point->x, from_z = i ? point[-1].z : point->z;
        double knots = vel;
        if (info && i + 1 == info->current) {
            from_x = u->x;
            from_z = u->z;
            knots = info->knots < 60 ? vel : info->knots;   /* on the ground */
        }
        if (ahead) {
            double leg = hypot(point->x - from_x, point->z - from_z);
            distance += leg;
            seconds += leg / MILE / SDL_max(knots, 1) * 3600;
        }
        plan_get(&p->plan, point, "alt", &alt);
        plan_get(&p->plan, point, "vel", &vel);
        if (i < first || i >= first + rows) continue;
        bool aims = plan_get(&p->plan, point, "targets", &target);
        snprintf(actions, sizeof actions, "%s%s%s%s",
                 plan_get(&p->plan, point, "TFR", NULL) ? "low " : "",
                 plan_get(&p->plan, point, "takeOff", NULL) ? "take off " : "",
                 plan_get(&p->plan, point, "land", NULL) ? "land " : "",
                 aims && target > 0 && target < (int)SDL_arraysize(target_names) ?
                 target_names[target] : "");
        SDL_FRect row = {x - 6, y, PANEL - 16, ROW};
        bool hot = under_pointer(p, &row) || (p->hover.kind == ON_POINT && p->hover.index == i);
        if (under_pointer(p, &row)) p->hover = (Target){ON_POINT, i};
        if (i == p->point || hot) {
            color(p, i == p->point ? 70 : 58, i == p->point ? 85 : 62, i == p->point ? 130 : 70);
            SDL_RenderFillRect(p->renderer, &row);
        }
        if (hot) {
            color(p, 200, 200, 200);
            SDL_RenderRect(p->renderer, &row);
        }
        float middle = y + ROW / 2.0f;
        if (ahead) color(p, 235, 235, 235);
        else color(p, 140, 143, 148);
        if (info && i + 1 == info->current) color(p, 140, 255, 140);
        text_right(p, x + 18, middle, "%d", i + 1);
        text_right(p, x + 70, middle, "%d", (int)alt);
        text_right(p, x + 120, middle, "%d", (int)vel);
        if (ahead) {
            text_right(p, x + 164, middle, "%.1f", distance / MILE);
            if (knots > 0 && seconds < 36000)
                text_right(p, x + 214, middle, "%d:%02d", (int)seconds / 60, (int)seconds % 60);
        }
        text(p, x + 226, middle, actions);
        add_button(p, row, DO_POINT, NULL, i);
        y += ROW;
    }
    return y;
}

static float draw_plan_buttons(Planner *p, float x, float y)
{
    char title[128];
    button(p, x, y, 30, "<", DO_MISSION, NULL, -1, false);
    button(p, x + 34, y, 30, ">", DO_MISSION, NULL, 1, false);
    snprintf(title, sizeof title, "%s %d of %d", p->kind, p->mission - p->first + 1,
             p->limit - p->first);
    color(p, 255, 255, 255);
    text_draw(p->renderer, x + 76, y + BUTTON / 2.0f, TEXT + 1, FONT_BOLD, title);
    if (p->briefing) button(p, x + 272, y, 80, "Briefing", DO_BRIEFING, NULL, 0, !briefing_hidden);
    y += BUTTON + 6;
    button(p, x, y, 84, "Save", DO_SAVE, NULL, 0, p->plan.modified);
    button(p, x + 88, y, 84, "Fly", DO_FLY, NULL, 0, false);
    button(p, x + 176, y, 92, "All units", DO_ENEMIES, NULL, 0, p->enemies);
    button(p, x + 272, y, 80, "Grid", DO_GRID, NULL, 0, p->grid);
    return y + BUTTON + 14;
}

static float draw_live_buttons(Planner *p, float x, float y)
{
    color(p, 255, 255, 255);
    if (p->now.result > 0) color(p, 120, 230, 120);
    else if (p->now.result < 0) color(p, 255, 120, 100);
    text_draw(p->renderer, x, y + BUTTON / 2.0f, TEXT + 1, FONT_BOLD,
              p->now.result > 0 ? "Mission won" : p->now.result < 0 ? "Mission lost" :
              p->paused ? "Live map, paused" : "Live map");
    if (p->briefing) button(p, x + 132, y, 74, "Briefing", DO_BRIEFING, NULL, 0, !briefing_hidden);
    button(p, x + 210, y, 68, "Picture", DO_PICTURE, NULL, 0, p->inset);
    button(p, x + 282, y, 70, "Cockpit", DO_COCKPIT, NULL, 0, false);
    y += BUTTON + 6;
    button(p, x, y, 84, p->paused ? "Go on" : "Pause", DO_PAUSE, NULL, 0, p->paused);
    button(p, x + 88, y, 60, "1\u00d7", DO_SPEED, NULL, 1, !p->paused && p->now.speed != 2);
    button(p, x + 152, y, 60, "3\u00d7", DO_SPEED, NULL, 2, !p->paused && p->now.speed == 2);
    button(p, x + 216, y, 66, "Follow", DO_FOLLOW, NULL, 0, p->follow);
    button(p, x + 286, y, 66, "Grid", DO_GRID, NULL, 0, p->grid);
    y += BUTTON + 6;
    button(p, x, y, 174, p->asked == DO_RESTART ? "Restart: press again" : "Restart the mission",
           DO_RESTART, NULL, 0, p->asked == DO_RESTART);
    button(p, x + 178, y, 174, p->asked == DO_END ? "End: press again" : "End the mission",
           DO_END, NULL, 0, p->asked == DO_END);
    return y + BUTTON + 14;
}

static float draw_live_unit(Planner *p, float x, float y)
{
    const struct live_info *info = info_of(p, p->unit);
    const PlanPath *path = path_of(p, unit(p));
    char state[96];
    describe_unit(p, p->unit, state, sizeof state);
    color(p, 215, 215, 215);
    text(p, x, y + 8, strchr(state, ':') + 2);
    y += ROW + 4;
    if ((info->flags & LIVE_VISIBLE) && !(info->flags & LIVE_PLAYER)) {
        button(p, x, y, 84, "Look at it", DO_VIEW, NULL, 0, false);
    }
    if (may_edit(p) && path) {
        button(p, x + 88, y, 128, "Next waypoint", DO_NEXT, NULL, 0, false);
        button(p, x + 220, y, 132, info->flags & LIVE_AUTOPILOT ? "Autopilot on" : "Autopilot off",
               DO_AUTOPILOT, NULL, 0, (info->flags & LIVE_AUTOPILOT) != 0);
    }
    if (info->flags & LIVE_FREE) {
        y += BUTTON + 4;
        button(p, x, y, 128, "Take it over", DO_TAKE_OVER, NULL, 0, false);
    }
    return y + BUTTON + 10;
}

static void draw_panel(Planner *p)
{
    float x = map_width(p) + 14, y = 12;
    SDL_FRect panel = {map_width(p), 0, PANEL, map_height(p)};
    char title[128];
    color(p, 40, 43, 48);
    SDL_RenderFillRect(p->renderer, &panel);
    p->nbuttons = 0;
    y = p->live ? draw_live_buttons(p, x, y) : draw_plan_buttons(p, x, y);

    const PlanUnit *u = unit(p);
    if (!u) {
        color(p, 200, 200, 200);
        text(p, x, y + 8, p->live && !p->reported ? "Waiting for the simulator..." :
             "Click a unit on the map.");
        return;
    }
    if (p->live) snprintf(title, sizeof title, "%s", type_name(u->brain));
    else snprintf(title, sizeof title, "%s  (%s)", type_name(u->brain), u->name);
    SDL_FRect chip = {x, y, 12, 16};
    side_color(p, u->side);
    SDL_RenderFillRect(p->renderer, &chip);
    color(p, 255, 255, 255);
    text_draw(p->renderer, x + 20, y + 8, TEXT + 1, FONT_BOLD, title);
    const char *note = is_player(p, p->unit) ? "your aircraft"
                     : !p->live && !u->pilot && !strcmp(u->brain, "a10") ? "no AI pilot" : "";
    color(p, 180, 220, 180);
    text(p, x + 32 + text_width(TEXT + 1, FONT_BOLD, title), y + 8, note);
    y += ROW + 4;
    if (p->live) y = draw_live_unit(p, x, y);
    const PlanPath *path = path_of(p, u);
    if (!path) {
        bool can_have = may_edit(p) && (p->live || (u->side == 1 && can_move(u)));
        color(p, 200, 200, 200);
        text(p, x, y + 8, u->locked ? "This flight path cannot be edited." : "No flight path.");
        if (can_have) {
            button(p, x, y + ROW + 4, 120, "New path", DO_NEW, NULL, 0, false);
        }
        return;
    }
    int users = p->live ? 0 : plan_path_users(&p->plan, u->path);
    if (users > 1) {
        snprintf(title, sizeof title, "%d units share this path; edits affect one.", users);
        color(p, 170, 170, 170);
        text(p, x, y + 6, title);
        y += ROW;
    }
    bool chosen = p->point >= 0 && p->point < path->npoints;
    draw_table(p, path, x, y, map_height(p) - (chosen ? 148 : 8));
    if (chosen) {
        draw_point(p, path, x, map_height(p) - 142);
    }
}

static const char *help(const Planner *p)
{
    if (p->pad) {
        return p->live ? "A: select, drag   Y: add waypoint   X: delete   LB: pause   RB: speed   "
                         "LT RT: zoom   L click: look at it   R click: take over   B: back"
                       : "A: select, drag   Y: add waypoint   X: delete   LB RB: mission   "
                         "LT RT: zoom   D-pad: next unit, waypoint   B: back";
    }
    return p->live ? "Drag waypoints   Shift+click: add   Delete: remove   Wheel: zoom   "
                     "Space: pause   V: look at it   P: picture   B: briefing   T: take over   Esc: back"
                   : "Drag waypoints   Shift+click: add   Delete: remove   Wheel: zoom   "
                     "Drag the map: pan   Tab: next unit   B: briefing   Esc: leave";
}

/* In units, as set_scale chose them. */
static void get_size(const Planner *p, int *w, int *h)
{
    SDL_RendererLogicalPresentation mode;
    if (!SDL_GetRenderLogicalPresentation(p->renderer, w, h, &mode) || *w <= 0 || *h <= 0) {
        *w = 1280;
        *h = 800;
    }
}

static void draw(Planner *p)
{
    int w, h, pixels, lines;
    get_size(p, &w, &h);
    float density = SDL_GetRenderOutputSize(p->renderer, &pixels, &lines) ?
                    SDL_max((float)pixels / (float)w, 0.25f) : 1;
    if (!p->map || w != p->width || h != p->height || density != p->density) {
        p->width = SDL_max(w, PANEL + 64);
        p->height = SDL_max(h, STATUS + 64);
        p->density = density;
        SDL_DestroyTexture(p->map);
        p->map = SDL_CreateTexture(p->renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_TARGET,
                                   (int)ceilf(map_width(p) * density),
                                   (int)ceilf(map_height(p) * density));
        p->map_stale = true;
    }
    if (p->follow && unit(p) && !p->dragging) {
        p->cx = unit(p)->x;
        p->cz = unit(p)->z;
        p->map_stale = true;
    }
    if (p->map_stale) {
        draw_map(p);
    }
    place_chits(p);
    place_inset(p);
    place_notes(p);
    p->hover = p->pointing && !p->dragging && !p->moved ? target_at(p, p->at_x, p->at_y) :
               (Target){ON_NOTHING, -1};
    color(p, 0, 0, 0);
    SDL_RenderClear(p->renderer);
    /* First the panel: a row in it marks its waypoint on the map. */
    draw_panel(p);
    SDL_FRect area = {0, 0, map_width(p), map_height(p)};
    SDL_RenderTexture(p->renderer, p->map, NULL, &area);
    SDL_Rect clip = {0, 0, (int)area.w, (int)area.h};
    SDL_SetRenderClipRect(p->renderer, &clip);
    if (p->grid) {
        draw_grid(p);
    }
    const PlanPath *selected = path_of(p, unit(p));
    const PlanPath *hovered = p->hover.kind == ON_UNIT ?
                              path_of(p, &mission(p)->units[p->hover.index]) : NULL;
    for (int i = 0; i < mission(p)->nunits; ++i) {
        const PlanUnit *u = &mission(p)->units[i];
        const PlanPath *path = path_of(p, u);
        if (path && path != selected && path != hovered && visible(p, u)) {
            draw_path(p, path, PATH_OTHER, 0);
        }
    }
    if (hovered && hovered != selected) {
        draw_path(p, hovered, PATH_HOVERED, 0);
    }
    if (p->live) draw_trails(p);
    draw_chits(p);
    if (selected) {
        const struct live_info *info = info_of(p, p->unit);
        draw_path(p, selected, PATH_SELECTED, info ? info->current : 0);
    }
    draw_addition(p);
    draw_notes(p);
    draw_inset(p);
    draw_hint(p);
    if (p->hover.kind == ON_POINT && !on_map(p, p->at_x, p->at_y) && selected &&
        p->hover.index < selected->npoints) {
        const PlanWaypoint *point = &selected->points[p->hover.index];
        color(p, 255, 255, 255);
        ring(p, to_screen(p, point->x, point->z), 14);
    }
    SDL_SetRenderClipRect(p->renderer, NULL);
    if (p->message[0]) color(p, 255, 230, 140);
    else color(p, 205, 208, 212);
    text_draw(p->renderer, 8, map_height(p) + STATUS / 2.0f, SMALL, FONT_PLAIN,
              p->message[0] ? p->message : help(p));
}

/* ---- Editing ---------------------------------------------------------------- */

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
    return may_edit(p) ? plan_edit_path(&p->plan, p->mission, p->unit) : NULL;
}

static void order(Planner *p, enum live_order what, uint32_t value)
{
    p->live->order(what, p->now.units[p->unit].number, value, NULL, 0);
    ++p->orders;
}

/* The path belongs to the map until the simulator has it. */
static void changed(Planner *p)
{
    if (p->live) {
        p->edited = true;
        p->edited_unit = p->now.units[p->unit].number;
    }
}

/* Give an edited path to the simulator. */
static void commit(Planner *p)
{
    uint32_t words[LIVE_ORDER_LIMIT];
    struct live_info *info = info_of(p, p->unit);
    const PlanPath *path = path_of(p, unit(p));
    if (!p->edited) {
        return;
    }
    p->edited = false;
    if (!info || info->number != p->edited_unit || !path) {
        return;
    }
    size_t size = live_plan_write(&p->now, &p->plan, path, info->current, words);
    if (!size) {
        say(p, "The simulator cannot take these waypoints in this mission.");
        return;
    }
    p->live->order(LIVE_SET_PATH, info->number, 0, words, size);
    ++p->orders;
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

/* In flight the first waypoint of a new path lies ahead of the aircraft. */
static void new_live_path(Planner *p)
{
    PlanUnit *u = unit(p);
    struct live_info *info = info_of(p, p->unit);
    PlanPath *path = p->plan.paths[p->unit];
    memset(path, 0, sizeof *path);
    path->npoints = 1;
    path->points[0] = (PlanWaypoint){.x = u->x + info->ahead_x * 5 * MILE, .y = u->y,
                                     .z = u->z + info->ahead_z * 5 * MILE};
    u->path = p->unit;
    info->current = 1;
    p->point = 0;
    changed(p);
}

static void delete_point(Planner *p)
{
    PlanPath *path = p->point >= 0 ? editable(p) : NULL;
    struct live_info *info = info_of(p, p->unit);
    if (!path || plan_delete(&p->plan, path, p->point) != 0) {
        return;
    }
    if (info && info->current > p->point + 1) --info->current;
    if (info) info->current = SDL_min(info->current, path->npoints);
    p->point = SDL_min(p->point, path->npoints - 1);
    changed(p);
}

/* Turn the simulator's picture to a unit, or with 0 to the cockpit. */
static void look_at(Planner *p, uint32_t number)
{
    if (number == p->looking) return;
    p->looking = number;
    p->settle = number ? 12 : 0;
    p->live->order(number ? LIVE_VIEW : LIVE_COCKPIT, number, 0, NULL, 0);
    ++p->orders;
}

static void press(Planner *p, const Button *b)
{
    PlanPath *path;
    struct live_info *info = info_of(p, p->unit);
    int32_t value = 0;
    const Action asked = p->asked;
    p->message[0] = 0;
    p->asked = DO_NONE;
    switch (b->action) {
    case DO_MISSION:
        select_mission(p, step_mission(p, p->mission, b->arg));
        break;
    case DO_BRIEFING:
        briefing_hidden = !briefing_hidden;
        break;
    case DO_POINT:
        p->point = b->arg;
        break;
    case DO_STEP:
        path = editable(p);
        if (path && p->point >= 0) {
            bool targets = !strcmp(b->command, "targets");
            int limit = targets ? (int)SDL_arraysize(target_names) - 1 :
                        !strcmp(b->command, "alt") ? 40000 : 900;
            /* Continue from the value in force at this waypoint. */
            for (int i = 0; i <= p->point; ++i) {
                plan_get(&p->plan, &path->points[i], b->command, &value);
            }
            value = SDL_clamp(value + b->arg, 0, limit);
            plan_set(&p->plan, path, p->point, b->command, 1, value);
            changed(p);
        }
        break;
    case DO_TOGGLE:
        path = editable(p);
        if (!path || p->point < 0) {
            break;
        }
        if (!b->arg || plan_get(&p->plan, &path->points[p->point], b->command, NULL)) {
            plan_clear(&p->plan, path, p->point, b->command);
        } else {
            /* TFR carries an argument in the shipped scripts. */
            plan_set(&p->plan, path, p->point, b->command, !strcmp(b->command, "TFR"), 1);
        }
        changed(p);
        break;
    case DO_NEW:
        if (p->live) new_live_path(p);
        else new_path(p);
        break;
    case DO_DELETE:
        delete_point(p);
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
    case DO_FOLLOW:
        p->follow = !p->follow;
        break;
    case DO_PAUSE:
        p->paused = !p->paused;
        p->live->pause(p->paused);
        break;
    case DO_SPEED:
        if (p->paused) p->live->pause(p->paused = false);
        p->live->order(LIVE_SET_SPEED, 0, (uint32_t)b->arg, NULL, 0);
        ++p->orders;
        break;
    case DO_NEXT:
        if (info && may_edit(p)) order(p, LIVE_NEXT, 0);
        break;
    case DO_AUTOPILOT:
        if (info && may_edit(p)) order(p, LIVE_SET_AUTOPILOT, !(info->flags & LIVE_AUTOPILOT));
        break;
    case DO_VIEW:
        if (info && (info->flags & LIVE_VISIBLE)) {
            commit(p);
            order(p, info->flags & LIVE_PLAYER ? LIVE_COCKPIT : LIVE_VIEW, 0);
            p->running = false;
            p->chosen = true;
        }
        break;
    case DO_TAKE_OVER:
        if (info && (info->flags & LIVE_FREE)) {
            commit(p);
            order(p, LIVE_TAKE_OVER, 0);
            p->running = false;
            p->chosen = true;
        }
        break;
    case DO_COCKPIT:
        commit(p);
        p->live->order(LIVE_COCKPIT, 0, 0, NULL, 0);
        p->running = false;
        p->chosen = true;
        break;
    case DO_RESTART:
    case DO_END:
        if (asked != b->action) {
            p->asked = b->action;
            break;
        }
        p->live->finish(b->action == DO_RESTART);
        p->running = false;
        p->chosen = true;
        break;
    case DO_PICTURE:
        p->inset = !p->inset;
        if (!p->inset) look_at(p, p->looked_before);
        break;
    default:
        break;
    }
}

static void add_waypoint(Planner *p, float sx, float sy)
{
    PlanPath *path = editable(p);
    struct live_info *info = info_of(p, p->unit);
    if (!path) {
        say(p, p->live ? "Select a friendly aircraft first." :
            "Select a friendly unit with a flight path first.");
        return;
    }
    int at = insertion(p, path, sx, sy);
    double x, z;
    to_world(p, sx, sy, &x, &z);
    if (plan_insert(&p->plan, path, at, x, z) != 0) {
        say(p, "A path can have at most 20 waypoints.");
        return;
    }
    p->point = at;
    if (info) {
        /* An aircraft that has finished its path gets a new destination. The
         * player chooses when to begin. */
        if (!info->current && !(info->flags & LIVE_PLAYER)) info->current = at + 1;
        else if (info->current && at + 1 < info->current) ++info->current;
    }
    changed(p);
}

/* ---- Input ------------------------------------------------------------------ */

/* It can be dragged; a double click goes there. */
static void press_inset(Planner *p)
{
    Uint64 now = SDL_GetTicks();
    if (p->inset_click && now - p->inset_click < 500) {
        Button view = {.action = DO_VIEW};
        press(p, &view);
        return;
    }
    p->inset_click = now;
    p->inset_held = true;
    p->grab_x = p->press_x - p->inset_box.x;
    p->grab_y = p->press_y - p->inset_box.y;
}

static void drag_inset(Planner *p, float x, float y)
{
    float w = map_width(p) - p->inset_box.w - 4, h = map_height(p) - p->inset_box.h - 4;
    inset_place.set = true;
    inset_place.x = SDL_clamp((x - p->grab_x - 2) / SDL_max(w, 1), 0, 1);
    inset_place.y = SDL_clamp((y - p->grab_y - 2) / SDL_max(h, 1), 0, 1);
    p->inset_click = 0;
}

static void mouse_down(Planner *p, float x, float y, bool shift)
{
    SDL_FPoint at = {x, y};
    p->press_x = x;
    p->press_y = y;
    p->moved = p->quit_asked = false;
    p->pressed = (Target){ON_NOTHING, -1};
    if (p->inset_box.w > 0 && SDL_PointInRectFloat(&at, &p->inset_box)) {
        press_inset(p);
        return;
    }
    p->inset_click = 0;
    if (!on_map(p, x, y)) {
        for (int i = p->nbuttons - 1; i >= 0; --i) {
            if (SDL_PointInRectFloat(&at, &p->buttons[i].box)) {
                Button b = p->buttons[i];
                press(p, &b);
                if (b.action == DO_STEP) {
                    p->held = b;
                    p->repeat_time = SDL_GetTicks() + 400;
                }
                return;
            }
        }
        return;
    }
    p->message[0] = 0;
    if (shift) {
        add_waypoint(p, x, y);
        p->dragging = p->point >= 0;
        return;
    }
    p->pressed = target_at(p, x, y);
    if (p->pressed.kind == ON_POINT) {
        p->point = p->pressed.index;
        p->dragging = true;
        return;
    }
    p->panning = true;
}

/* A unit is selected on release: a drag that begins on one moves the map. */
static void mouse_up(Planner *p)
{
    if (p->panning && !p->moved && p->pressed.kind == ON_UNIT &&
        p->pressed.index < mission(p)->nunits) {
        commit(p);
        p->unit = p->pressed.index;
        p->point = -1;
    }
    p->dragging = p->panning = p->moved = p->inset_held = false;
    p->held.action = DO_NONE;
}

static void mouse_move(Planner *p, float x, float y, float dx, float dy)
{
    if (!p->dragging && !p->panning && !p->inset_held) {
        return;
    }
    if (!p->moved && hypotf(x - p->press_x, y - p->press_y) < 4) {
        return; /* A click should not copy or shift a path. */
    }
    if (p->inset_held) {
        drag_inset(p, x, y);
    } else if (p->dragging) {
        PlanPath *path = editable(p);
        double wx, wz;
        to_world(p, x, y, &wx, &wz);
        if (path && p->point >= 0 && p->point < path->npoints) {
            plan_move(&p->plan, path, p->point, wx, wz);
            changed(p);
        } else {
            say(p, "This path cannot be changed.");
        }
    } else {
        p->cx -= (p->moved ? dx : x - p->press_x) * p->scale;
        p->cz += (p->moved ? dy : y - p->press_y) * p->scale;
        p->map_stale = true;
        p->follow = false;
    }
    p->moved = true;
}

/* What is at X, Y stays there. Beside the map: the centre. */
static void zoom(Planner *p, float x, float y, double factor)
{
    double wx, wz, nx, nz;
    if (!on_map(p, x, y)) {
        x = map_width(p) / 2;
        y = map_height(p) / 2;
    }
    to_world(p, x, y, &wx, &wz);
    p->scale = SDL_clamp(p->scale * factor, 5.0, 40000.0);
    to_world(p, x, y, &nx, &nz);
    p->cx += wx - nx;
    p->cz += wz - nz;
    p->map_stale = true;
}

static void show_place(Planner *p, double x, double z)
{
    SDL_FPoint s = to_screen(p, x, z);
    if (s.x < 20 || s.y < 20 || s.x > map_width(p) - 20 || s.y > map_height(p) - 20) {
        p->cx = x;
        p->cz = z;
        p->map_stale = true;
    }
}

static void step_unit(Planner *p, int by)
{
    int n = mission(p)->nunits;
    commit(p);
    for (int i = 1; i <= n; ++i) {
        int next = ((p->unit < 0 && by < 0 ? 0 : p->unit) + (by * i) % n + n) % n;
        if (visible(p, &mission(p)->units[next])) {
            p->unit = next;
            p->point = -1;
            show_place(p, unit(p)->x, unit(p)->z);
            return;
        }
    }
}

static void step_point(Planner *p, int by)
{
    const PlanPath *path = path_of(p, unit(p));
    if (!path) {
        return;
    }
    p->point = p->point < 0 ? (by > 0 ? 0 : path->npoints - 1) :
               SDL_clamp(p->point + by, 0, path->npoints - 1);
    show_place(p, path->points[p->point].x, path->points[p->point].z);
}

static void leave(Planner *p)
{
    if (!p->live && p->plan.modified && !p->quit_asked) {
        p->quit_asked = true;
        say(p, "Unsaved changes. Save keeps them, leave again to discard them.");
        app_hooks.stay();
    } else {
        commit(p);
        p->running = false;
    }
}

static void key_down(Planner *p, SDL_Keycode key, bool ctrl)
{
    Button b = {.arg = 0};
    const bool live = p->live != NULL;
    float x = p->pointing ? p->at_x : -1, y = p->at_y;
    switch (key) {
    case SDLK_PAGEUP: b.action = live ? DO_NONE : DO_MISSION; b.arg = -1; break;
    case SDLK_PAGEDOWN: b.action = live ? DO_NONE : DO_MISSION; b.arg = 1; break;
    case SDLK_DELETE:
    case SDLK_BACKSPACE: b.action = DO_DELETE; break;
    case SDLK_E: b.action = live ? DO_NONE : DO_ENEMIES; break;
    case SDLK_G: b.action = DO_GRID; break;
    case SDLK_B: b.action = p->briefing ? DO_BRIEFING : DO_NONE; break;
    case SDLK_F: b.action = live ? DO_FOLLOW : DO_FLY; break;
    case SDLK_S: b.action = ctrl && !live ? DO_SAVE : DO_NONE; break;
    case SDLK_SPACE: b.action = live ? DO_PAUSE : DO_NONE; break;
    case SDLK_1: b.action = live ? DO_SPEED : DO_NONE; b.arg = 1; break;
    case SDLK_3: b.action = live ? DO_SPEED : DO_NONE; b.arg = 2; break;
    case SDLK_V: b.action = live ? DO_VIEW : DO_NONE; break;
    case SDLK_C: b.action = live ? DO_COCKPIT : DO_NONE; break;
    case SDLK_T: b.action = live ? DO_TAKE_OVER : DO_NONE; break;
    case SDLK_P: b.action = live ? DO_PICTURE : DO_NONE; break;
    case SDLK_R: b.action = live ? DO_RESTART : DO_NONE; break;
    case SDLK_Q: b.action = live ? DO_END : DO_NONE; break;
    case SDLK_N: b.action = live ? DO_NEXT : DO_NONE; break;
    case SDLK_A: b.action = live ? DO_AUTOPILOT : DO_NONE; break;
    case SDLK_HOME: frame_mission(p); p->follow = false; return;
    case SDLK_PLUS:
    case SDLK_KP_PLUS:
    case SDLK_EQUALS: zoom(p, x, y, 0.8); return;
    case SDLK_KP_MINUS:
    case SDLK_MINUS: zoom(p, x, y, 1.25); return;
    case SDLK_TAB: step_unit(p, 1); return;
    case SDLK_UP: step_point(p, -1); return;
    case SDLK_DOWN: step_point(p, 1); return;
    default: return;
    }
    press(p, &b);
}

static void pad_down(Planner *p, int pressed)
{
    const bool live = p->live != NULL;
    p->pad = p->pointing = true;
    switch (pressed) {
    case SDL_GAMEPAD_BUTTON_SOUTH: mouse_down(p, p->at_x, p->at_y, false); break;
    case SDL_GAMEPAD_BUTTON_NORTH:
        /* Held, it drags the new waypoint. */
        if (on_map(p, p->at_x, p->at_y)) mouse_down(p, p->at_x, p->at_y, true);
        break;
    case SDL_GAMEPAD_BUTTON_WEST: key_down(p, SDLK_DELETE, false); break;
    case SDL_GAMEPAD_BUTTON_EAST:
    case SDL_GAMEPAD_BUTTON_BACK: leave(p); break;
    case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER:
        key_down(p, live ? SDLK_SPACE : SDLK_PAGEUP, false);
        break;
    case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER:
        key_down(p, !live ? SDLK_PAGEDOWN : p->now.speed == 2 ? SDLK_1 : SDLK_3, false);
        break;
    case SDL_GAMEPAD_BUTTON_LEFT_STICK: key_down(p, SDLK_V, false); break;
    case SDL_GAMEPAD_BUTTON_RIGHT_STICK: key_down(p, SDLK_T, false); break;
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: step_unit(p, 1); break;
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT: step_unit(p, -1); break;
    case SDL_GAMEPAD_BUTTON_DPAD_UP: step_point(p, -1); break;
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN: step_point(p, 1); break;
    default: break;
    }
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
        if (event->gbutton.button == SDL_GAMEPAD_BUTTON_SOUTH ||
            event->gbutton.button == SDL_GAMEPAD_BUTTON_NORTH) mouse_up(p);
        break;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:
        read_stick(p, event);
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
        if (event->button.button == SDL_BUTTON_LEFT) {
            mouse_down(p, event->button.x, event->button.y, p->shift);
        }
        break;
    case SDL_EVENT_MOUSE_BUTTON_UP:
        if (event->button.button == SDL_BUTTON_LEFT) mouse_up(p);
        break;
    case SDL_EVENT_MOUSE_MOTION:
        if (p->pad) SDL_ShowCursor();
        p->pad = false;
        p->pointing = true;
        p->at_x = event->motion.x;
        p->at_y = event->motion.y;
        mouse_move(p, event->motion.x, event->motion.y, event->motion.xrel, event->motion.yrel);
        break;
    case SDL_EVENT_WINDOW_MOUSE_LEAVE:
        if (!p->pad && !p->dragging) p->pointing = false;
        break;
    case SDL_EVENT_MOUSE_WHEEL:
        if (!scroll_notes(p, event->wheel.mouse_x, event->wheel.mouse_y, -3 * event->wheel.y) &&
            event->wheel.mouse_x < map_width(p)) {
            zoom(p, event->wheel.mouse_x, event->wheel.mouse_y, pow(0.8, event->wheel.y));
        }
        break;
    case SDL_EVENT_KEY_UP:
        if (event->key.key == SDLK_LSHIFT || event->key.key == SDLK_RSHIFT) p->shift = false;
        break;
    case SDL_EVENT_KEY_DOWN:
        if (event->key.key == SDLK_LSHIFT || event->key.key == SDLK_RSHIFT) {
            p->shift = true;
        } else if (event->key.key == SDLK_ESCAPE) {
            if (!event->key.repeat) leave(p);
        } else {
            key_down(p, event->key.key, (event->key.mod & SDL_KMOD_CTRL) != 0);
        }
        break;
    default:
        break;
    }
}

/* Gamepad: the left stick moves a pointer, the right one the map, and the
   triggers zoom at the pointer. */
static void move_sticks(Planner *p)
{
    Uint64 now = SDL_GetTicks();
    double seconds = SDL_min(now - p->stick_time, 100) / 1000.0;
    double *s = p->stick;
    p->stick_time = now;
    if (s[0] != 0 || s[1] != 0) {
        /* Slower over something that can be selected. */
        double speed = (p->hover.kind != ON_NOTHING ? 450 : 800) * seconds;
        float dx = (float)(s[0] * fabs(s[0]) * speed), dy = (float)(s[1] * fabs(s[1]) * speed);
        p->pad = p->pointing = true;
        p->at_x = SDL_clamp(p->at_x + dx, 0, (float)p->width - 1);
        p->at_y = SDL_clamp(p->at_y + dy, 0, (float)p->height - 1);
        mouse_move(p, p->at_x, p->at_y, dx, dy);
        SDL_HideCursor();
    }
    if (s[3] != 0 && p->pad && scroll_notes(p, p->at_x, p->at_y, (float)(s[3] * 20 * seconds))) {
        /* It reads instead of moving the map. */
    } else if (s[2] != 0 || s[3] != 0) {
        p->cx += s[2] * 600 * seconds * p->scale;
        p->cz -= s[3] * 600 * seconds * p->scale;
        p->map_stale = true;
        p->follow = false;
    }
    if (s[4] != 0 || s[5] != 0) {
        p->pad = p->pointing = true;
        SDL_HideCursor();
        zoom(p, p->at_x, p->at_y, pow(4, (s[4] - s[5]) * seconds));
    }
    if (p->held.action != DO_NONE && now >= p->repeat_time) {
        Button b = p->held;
        p->repeat_time = now + 60;
        press(p, &b);
    }
}

static void draw_pointer(Planner *p)
{
    if (!p->pad) return;
    SDL_FPoint s = {p->at_x, p->at_y};
    for (int k = 0; k < 2; ++k) {
        float reach = k ? 10 : 11, width = k ? 1.6f : 4;
        color(p, k ? 255 : 0, k ? 255 : 0, k ? 255 : 0);
        line(p, (SDL_FPoint){s.x - reach, s.y}, (SDL_FPoint){s.x + reach, s.y}, width);
        line(p, (SDL_FPoint){s.x, s.y - reach}, (SDL_FPoint){s.x, s.y + reach}, width);
    }
}

/* ---- A running mission ------------------------------------------------------- */

static int find_number(Planner *p, uint32_t number)
{
    for (int i = 0; i < mission(p)->nunits; ++i) {
        if (p->now.units[i].number == number) return i;
    }
    return -1;
}

static void extend_trails(Planner *p)
{
    for (int i = 0; i < mission(p)->nunits && i < LIVE_UNIT_LIMIT; ++i) {
        const PlanUnit *u = &mission(p)->units[i];
        int k = 0;
        while (k < LIVE_UNIT_LIMIT - 1 && p->trails[k].number &&
               p->trails[k].number != p->now.units[i].number) ++k;
        Trail *trail = &p->trails[k];
        if (trail->number && trail->number != p->now.units[i].number) continue;
        trail->number = p->now.units[i].number;
        int last = (trail->count + TRAIL - 1) % TRAIL;
        if (trail->count && hypot(u->x - trail->x[last], u->z - trail->z[last]) < MILE / 8) continue;
        trail->x[trail->count % TRAIL] = (float)u->x;
        trail->z[trail->count++ % TRAIL] = (float)u->z;
    }
}

static void take_report(Planner *p, const uint32_t *words, size_t size, int units)
{
    struct live_info *info = info_of(p, p->unit);
    uint32_t selected = info ? info->number : 0;
    const PlanPath *path = path_of(p, unit(p));
    /* An edited path is newer than the report until the order is done. */
    bool keep = path && (p->edited || p->now.done != p->orders);
    PlanPath *mine = keep ? malloc(sizeof *mine) : NULL;
    int current = info ? info->current : 0;
    if (mine) *mine = *path;
    if (!live_plan_read(&p->now, &p->plan, p->mission, words, size, units)) {
        say(p, "The simulator sent a report that cannot be read.");
        free(mine);
        return;
    }
    if (!p->reported) {
        p->orders = p->now.done;
        for (int i = 0; i < units; ++i) {
            if (is_player(p, i)) p->unit = i;
        }
        if (p->now.viewed && find_number(p, p->now.viewed) >= 0) {
            p->unit = find_number(p, p->now.viewed);
        }
        frame_mission(p);
        p->reported = true;
        p->looked_before = p->looking = p->now.viewed;
        extend_trails(p);
        return;
    }
    p->unit = selected ? find_number(p, selected) : -1;
    extend_trails(p);
    if (mine && p->unit >= 0 && p->now.done != p->orders + p->edited) {
        *p->plan.paths[p->unit] = *mine;
        unit(p)->path = p->unit;
        p->now.units[p->unit].current = current;
    }
    free(mine);
    path = path_of(p, unit(p));
    if (!path) {
        p->point = -1;
        p->dragging = false;
    } else if (p->point >= path->npoints) {
        p->point = path->npoints - 1;
    }
}

static void follow_mission(Planner *p)
{
    size_t size;
    int units;
    bool ended = false;
    const uint32_t *words = p->live->report(&size, &units, &ended);
    if (words) take_report(p, words, size, units);
    if (ended) p->running = false;
    if (!p->dragging && p->held.action == DO_NONE) commit(p);
    const struct live_info *info = info_of(p, p->unit);
    if (p->reported && p->inset && info && p->now.done == p->orders &&
        (info->flags & (LIVE_VISIBLE | LIVE_PLAYER)))
        look_at(p, info->flags & LIVE_PLAYER ? 0 : info->number);
    /* While the mission stands still, orders need a step to be carried out. */
    bool waiting = !p->reported || p->now.done != p->orders;
    if (p->paused && (waiting || p->settle > 0) && SDL_GetTicks() >= p->step_time) {
        p->live->pause(true);
        p->step_time = SDL_GetTicks() + (waiting ? 100 : 30);
        if (!waiting) --p->settle;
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

/* ---- Running ----------------------------------------------------------------- */

static int snapshot(Planner *p, const char *path)
{
    draw(p);
    draw_pointer(p);
    SDL_Surface *surface = SDL_RenderReadPixels(p->renderer, NULL);
    bool ok = surface && SDL_SaveBMP(surface, path);
    SDL_DestroySurface(surface);
    if (!ok) {
        fprintf(stderr, "snapshot: %s\n", SDL_GetError());
    }
    return ok ? 0 : 1;
}

/* Scripted input for tests: click X Y, shift X Y, drag X Y X2 Y2, move X Y,
   point X Y (with the gamepad's pointer), trigger SECONDS (zooms in there),
   key NAME, where X Y (prints the place on the map and what a click takes). */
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
        } else if ((!strcmp(word, "move") || !strcmp(word, "point")) &&
                   fscanf(fp, "%f %f", &p->at_x, &p->at_y) == 2) {
            p->pointing = true;
            p->pad = word[0] == 'p';
        } else if (!strcmp(word, "trigger") && fscanf(fp, "%f", &x) == 1) {
            p->stick[5] = 1;
            for (; x > 0; x -= 0.1f) {
                p->stick_time = SDL_GetTicks() - 100;
                move_sticks(p);
            }
            p->stick[5] = 0;
        } else if (!strcmp(word, "where") && fscanf(fp, "%f %f", &x, &y) == 2) {
            static const char *const kinds[] = {"nothing", "waypoint", "unit"};
            double wx, wz;
            Target t = target_at(p, x, y);
            to_world(p, x, y, &wx, &wz);
            printf("%.0f %.0f %s %d\n", wx, wz, kinds[t.kind], t.index + 1);
        } else {
            fprintf(stderr, "bad input near %s\n", word);
            rc = -1;
        }
        mouse_up(p);
    }
    fclose(fp);
    return rc;
}

/* Draw in units of about one pixel of a 1280x800 window, so that the text can
 * be read on a large screen and in the headset. */
static void set_scale(Planner *p)
{
    int w, h;
    if (!SDL_GetRenderOutputSize(p->renderer, &w, &h) || w <= 0 || h <= 0) return;
    double part = app_hooks.large_text ? 0.75 : 1;
    double scale = SDL_max(SDL_min(w / (1280 * part), h / (800 * part)), 0.7);
    SDL_SetRenderLogicalPresentation(p->renderer, (int)lround(w / scale), (int)lround(h / scale),
                                     SDL_LOGICAL_PRESENTATION_LETTERBOX);
}

int planner_run(SDL_Renderer *renderer, const struct planner_options *o)
{
    Planner state = {.unit = -1, .point = -1, .grid = true, .running = true,
                     .renderer = renderer, .enemies = o->all, .first = o->first,
                     .kind = o->kind ? o->kind : "Mission",
                     .output = o->output ? o->output : "plan.db", .live = o->live, .inset = true,
                     .find_briefing = o->briefing, .briefing_offset = o->briefing_offset};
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
    p->limit = o->limit ? SDL_min(o->first + o->limit, p->plan.nmissions) : p->plan.nmissions;
    for (int i = p->first; i < p->limit; ++i) {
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
    get_size(p, &p->width, &p->height);
    p->at_x = map_width(p) / 2;
    p->at_y = map_height(p) / 2;
    p->stick_time = SDL_GetTicks();
    if (p->live) {
        plan_empty(&p->plan);
        p->enemies = true;      /* the simulator tells only what the player's side knows */
        p->paused = p->live->paused;
    }
    select_mission(p, first);
    for (int i = 0; o->unit && i < mission(p)->nunits; ++i) {
        if (!strcmp(mission(p)->units[i].name, o->unit)) {
            p->unit = i;
        }
    }
    if (o->input && replay(p, o->input) != 0) rc = -1;
    if (o->snapshot && rc == 0 && snapshot(p, o->snapshot) != 0) rc = -1;
    if (!o->snapshot && !o->input) {
        bool free_stick = app_hooks.free_stick;
        app_hooks.free_stick = true;
        SDL_ShowCursor();
        while (p->running) {
            SDL_Event event;
            set_scale(p);
            if (p->live) follow_mission(p);
            while (p->running && app_hooks.poll(&event)) {
                SDL_ConvertEventToRenderCoordinates(renderer, &event);
                handle(p, &event);
            }
            if (!p->running) break;
            move_sticks(p);
            draw(p);
            draw_pointer(p);
            app_hooks.present(renderer);
        }
        app_hooks.free_stick = free_stick;
        SDL_ShowCursor();
        if (p->live && p->reported && !p->chosen) look_at(p, p->looked_before);
    }
    if (rc == 0 && p->fly) rc = p->mission + 1;
done:
    SDL_free(p->briefing);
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
