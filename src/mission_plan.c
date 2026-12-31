/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "mission_plan.h"

#include "db_mesh.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { HEADER = 0x14, GROUP = 0x20, LEAF = 0x24, CHILD = 0x24, LOD = 0x1c, FACE = 0x12, DEPTH = 32 };

static uint16_t ru16(const unsigned char *p)
{
    return (uint16_t)(p[0] | p[1] << 8);
}

static uint32_t ru32(const unsigned char *p)
{
    return ru16(p) | (uint32_t)ru16(p + 2) << 16;
}

static void wu16(unsigned char *p, unsigned v)
{
    p[0] = (unsigned char)v;
    p[1] = (unsigned char)(v >> 8);
}

static void wu32(unsigned char *p, uint32_t v)
{
    wu16(p, v & 0xffff);
    wu16(p + 2, v >> 16);
}

static bool fits(const Plan *plan, uint32_t off, size_t bytes)
{
    return off <= plan->size && bytes <= plan->size - off;
}

static const char *symbol(const Plan *plan, unsigned id)
{
    return id < plan->nsymbols ? plan->symbols + id : "";
}

static int find_symbol(const Plan *plan, const char *name)
{
    for (size_t i = 0; i < plan->nsymbols; i += strlen(plan->symbols + i) + 1) {
        if (!strcmp(plan->symbols + i, name)) {
            return (int)i;
        }
    }
    return -1;
}

/* Names handed out by symbol() move when the table grows, so callers keep
   ids. Unit names point into plan->data, which stays in place. */
static int add_symbol(Plan *plan, const char *name)
{
    int id = find_symbol(plan, name);
    if (id >= 0) {
        return id;
    }
    size_t length = strlen(name) + 1;
    if (plan->nsymbols + length > 0xffff) {
        fprintf(stderr, "symbol table is full\n");
        return -1;
    }
    char *grown = realloc(plan->symbols, plan->nsymbols + length);
    if (!grown) {
        return -1;
    }
    plan->symbols = grown;
    memcpy(grown + plan->nsymbols, name, length);
    id = (int)plan->nsymbols;
    plan->nsymbols += length;
    return id;
}

/* Vertex number of a V<n> label, or 0. */
static int label_number(const char *name)
{
    if ((*name != 'V' && *name != 'v') || !isdigit((unsigned char)name[1])) {
        return 0;
    }
    char *end;
    long n = strtol(name + 1, &end, 10);
    return *end || n < 1 || n > 9999 ? 0 : (int)n;
}

/* Read one token and return the offset behind it, or 0. */
static uint32_t read_token(const Plan *plan, uint32_t off, PlanToken *token)
{
    if (!fits(plan, off, 4)) {
        return 0;
    }
    memset(token, 0, sizeof *token);
    token->symbol = ru16(plan->data + off);
    token->nargs = ru16(plan->data + off + 2);
    if (token->symbol >= plan->nsymbols || !fits(plan, off + 4, 4u * (size_t)token->nargs)) {
        return 0;
    }
    for (int i = 0; i < token->nargs && i < PLAN_MAX_ARGS; ++i) {
        token->args[i] = (int32_t)ru32(plan->data + off + 4 + 4 * (uint32_t)i);
    }
    return off + 4 + 4 * (uint32_t)token->nargs;
}

/* Fill a path from its leaf. Fails on anything the writer cannot repeat. */
static int read_path(const Plan *plan, uint32_t entry, PlanPath *path)
{
    const unsigned char *d = plan->data;
    uint32_t leaf = ru32(d + entry + 0x20);
    uint32_t lod = ru32(d + leaf + 0x14);
    if (!lod || !fits(plan, lod, LOD)) {
        return -1;
    }
    int nvertices = (int16_t)ru16(d + lod + 0xc);
    int exponent = (int16_t)ru16(d + lod + 0xe);
    uint32_t vertices = ru32(d + lod + 0x10);
    uint32_t faces = ru32(d + lod + 0x18);
    /* A rotated placement would need the inverse to write points back. */
    if (nvertices < 1 || ru16(d + lod + 0x16) != 1 ||
        abs(exponent) > 24 || !fits(plan, vertices, 6u * ((size_t)nvertices + 1)) ||
        !fits(plan, faces, FACE) || ru16(d + entry) != 0) {
        return -1;
    }
    /* The way runs along the outline from its end (0x10007ce4). */
    int count = ru16(d + faces + 8);
    uint32_t indices = ru32(d + faces + 4);
    if (count < 1 || count > PLAN_MAX_WAYPOINTS || !fits(plan, indices, 2 * (size_t)count)) {
        return -1;
    }
    path->symbol = ru16(d + leaf + 2);
    path->leaf = path->style = leaf;
    path->entry = entry;
    path->npoints = count;
    double scale = ldexp(1.0, -exponent);
    for (int i = 0; i < count; ++i) {
        int index = ru16(d + indices + 2 * (count - 1 - i));
        if (index >= nvertices) return -1;
        const unsigned char *v = d + vertices + 6 * index;
        PlanWaypoint *p = &path->points[i];
        p->x = (int32_t)ru32(d + entry + 0x14) + scale * (int16_t)ru16(v);
        p->y = (int32_t)ru32(d + entry + 0x18) + scale * (int16_t)ru16(v + 2);
        p->z = (int32_t)ru32(d + entry + 0x1c) + scale * (int16_t)ru16(v + 4);
    }
    uint32_t off = ru32(d + leaf + 0x20);
    PlanWaypoint *point = NULL;
    for (int i = 0, n = ru16(d + leaf + 6); i < n; ++i) {
        PlanToken token;
        off = read_token(plan, off, &token);
        if (!off || token.nargs > PLAN_MAX_ARGS) {
            return -1;
        }
        int number = label_number(symbol(plan, token.symbol));
        if (number) {
            if (number > count || path->points[number - 1].labelled) {
                return -1;
            }
            point = &path->points[number - 1];
            point->labelled = true;
            point->label = token;
        } else if (point && point->ntokens < PLAN_MAX_TOKENS) {
            point->tokens[point->ntokens++] = token;
        } else {
            return -1;
        }
    }
    return point ? 0 : -1;
}

static int read_paths(Plan *plan)
{
    const unsigned char *d = plan->data;
    unsigned count = ru16(d + plan->ordnance + 4);
    uint32_t entry = ru32(d + plan->ordnance + 12);
    plan->paths = calloc(count + 1, sizeof *plan->paths);
    if (!plan->paths) {
        return -1;
    }
    for (unsigned i = 0; i < count; ++i, entry += CHILD) {
        uint32_t leaf = ru32(d + entry + 0x20);
        PlanToken first;
        if (d[leaf] != 2 || !fits(plan, leaf, LEAF) || !ru16(d + leaf + 6) ||
            !read_token(plan, ru32(d + leaf + 0x20), &first) ||
            !label_number(symbol(plan, first.symbol))) {
            continue;
        }
        PlanPath *path = calloc(1, sizeof *path);
        if (!path) {
            return -1;
        }
        if (read_path(plan, entry, path) != 0) {
            fprintf(stderr, "path %s cannot be edited\n", symbol(plan, ru16(d + leaf + 2)));
            free(path);
            continue;
        }
        plan->paths[plan->npaths++] = path;
    }
    return 0;
}

static Placement compose(const Placement *p, const unsigned char *entry)
{
    float r[9];
    for (int i = 0; i < 9; ++i) {
        r[i] = (float)(int16_t)ru16(entry + 2 + 2 * i) / 16384.0f;
    }
    Vec3 axes[4];
    for (int i = 0; i < 4; ++i) {
        float a, b, c;
        if (i < 3) {
            a = r[3 * i], b = r[3 * i + 1], c = r[3 * i + 2];
        } else {
            a = (float)(int32_t)ru32(entry + 0x14);
            b = (float)(int32_t)ru32(entry + 0x18);
            c = (float)(int32_t)ru32(entry + 0x1c);
        }
        axes[i] = (Vec3){a * p->x.x + b * p->y.x + c * p->z.x,
                         a * p->x.y + b * p->y.y + c * p->z.y,
                         a * p->x.z + b * p->y.z + c * p->z.z};
    }
    Vec3 pos = {axes[3].x + p->pos.x, axes[3].y + p->pos.y, axes[3].z + p->pos.z};
    return (Placement){axes[0], axes[1], axes[2], pos};
}

static int find_path(const Plan *plan, unsigned id)
{
    for (int i = 0; i < plan->npaths; ++i) {
        if (plan->paths[i]->symbol == id) {
            return i;
        }
    }
    return -1;
}

/* Collect the chits below a mission. db_mesh checked the node ranges,
   but shared nodes can still form deep graphs. */
static int read_units(Plan *plan, PlanMission *mission, uint32_t off, Placement world,
                      int side, bool discovered, int depth, int *visits)
{
    const unsigned char *d = plan->data;
    if (depth > DEPTH || ++*visits > 200000) {
        fprintf(stderr, "mission %s nests too deeply\n", mission->name);
        return -1;
    }
    if (d[off] != 1) {
        return 0;
    }
    PlanUnit unit = {.node = off, .name = symbol(plan, ru16(d + off + 2)), .path = -1,
                     .x = world.pos.x, .y = world.pos.y, .z = world.pos.z};
    uint32_t prop = ru32(d + off + 0x10);
    bool chit = false, path_next = false;
    for (int i = 0, n = ru16(d + off + 6); i < n; ++i) {
        PlanToken token;
        prop = read_token(plan, prop, &token);
        if (!prop) {
            return -1;
        }
        const char *name = symbol(plan, token.symbol);
        if (path_next) {
            unit.path = find_path(plan, token.symbol);
            unit.locked = unit.path < 0;
            path_next = false;
        } else if (chit && !unit.brain) {
            unit.brain = name;
        } else if (!strcmp(name, "chit")) {
            chit = true;
        } else if (!strcmp(name, "path")) {
            path_next = true;
        } else if (!strcmp(name, "pilot")) {
            unit.pilot = true;
        } else if (!strcmp(name, "discovered")) {
            discovered = true;
        } else if (!strcmp(name, "side") && token.nargs == 1) {
            side = token.args[0];
        }
    }
    if (chit && unit.brain) {
        PlanUnit *grown = realloc(mission->units,
                                  ((size_t)mission->nunits + 1) * sizeof *grown);
        if (!grown) {
            return -1;
        }
        unit.side = side;
        unit.discovered = discovered;
        mission->units = grown;
        grown[mission->nunits++] = unit;
    }
    uint32_t entry = ru32(d + off + 12);
    for (int i = 0, n = ru16(d + off + 4); i < n; ++i, entry += CHILD) {
        if (read_units(plan, mission, ru32(d + entry + 0x20), compose(&world, d + entry),
                       side, discovered, depth + 1, visits) != 0) {
            return -1;
        }
    }
    return 0;
}

static uint32_t find_child(const Plan *plan, uint32_t group, const char *name)
{
    const unsigned char *d = plan->data;
    uint32_t entry = ru32(d + group + 12);
    for (int i = 0, n = ru16(d + group + 4); i < n; ++i, entry += CHILD) {
        uint32_t off = ru32(d + entry + 0x20);
        if (d[off] == 1 && !strcmp(symbol(plan, ru16(d + off + 2)), name)) {
            return entry;
        }
    }
    return 0;
}

int plan_open_memory(Plan *plan, const void *bytes, size_t size)
{
    memset(plan, 0, sizeof *plan);
    /* Reuse the viewer's range and cycle checks for the whole graph. */
    DbFile check;
    if (db_open_memory(bytes, size, &check) != 0) {
        return -1;
    }
    db_close(&check);
    unsigned nsymbols = ru16((const unsigned char *)bytes + 8);
    plan->data = malloc(size);
    plan->symbols = malloc(nsymbols + 1u);
    if (!plan->data || !plan->symbols) {
        plan_close(plan);
        return -1;
    }
    memcpy(plan->data, bytes, size);
    plan->size = size;
    const unsigned char *d = plan->data;
    memcpy(plan->symbols, d + ru32(d + 10), nsymbols);
    plan->nsymbols = nsymbols;
    uint32_t root = ru32(d + 4);
    uint32_t world = 0, ordnance = 0;
    if (nsymbols && !plan->symbols[nsymbols - 1] && d[root] == 1) {
        world = find_child(plan, root, "WORLD");
        ordnance = find_child(plan, root, "ORDNANCE");
    }
    if (!world || !ordnance) {
        fprintf(stderr, "no missions in this database\n");
        plan_close(plan);
        return -1;
    }
    plan->ordnance = ru32(d + ordnance + 0x20);
    const Placement identity = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {0, 0, 0}};
    Placement place = compose(&identity, d + world);
    uint32_t group = ru32(d + world + 0x20);
    int count = ru16(d + group + 4);
    plan->missions = calloc((size_t)count + 1, sizeof *plan->missions);
    if (!plan->missions || read_paths(plan) != 0) {
        plan_close(plan);
        return -1;
    }
    uint32_t entry = ru32(d + group + 12);
    int visits = 0;
    for (int i = 0; i < count; ++i, entry += CHILD) {
        uint32_t off = ru32(d + entry + 0x20);
        if (d[off] != 1) {
            continue;
        }
        PlanMission *mission = &plan->missions[plan->nmissions++];
        mission->name = symbol(plan, ru16(d + off + 2));
        if (read_units(plan, mission, off, compose(&place, d + entry), 0, false, 0,
                       &visits) != 0) {
            plan_close(plan);
            return -1;
        }
    }
    /* Point names into the file image, which never moves. */
    const char *names = (const char *)d + ru32(d + 10);
    for (int i = 0; i < plan->nmissions; ++i) {
        PlanMission *mission = &plan->missions[i];
        mission->name = names + (mission->name - plan->symbols);
        for (int j = 0; j < mission->nunits; ++j) {
            mission->units[j].name = names + (mission->units[j].name - plan->symbols);
            mission->units[j].brain = names + (mission->units[j].brain - plan->symbols);
        }
    }
    return 0;
}

int plan_open(Plan *plan, const char *path)
{
    memset(plan, 0, sizeof *plan);
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        fprintf(stderr, "cannot open %s\n", path);
        return -1;
    }
    long size = fseek(fp, 0, SEEK_END) == 0 ? ftell(fp) : -1;
    unsigned char *bytes = size > 0 ? malloc((size_t)size) : NULL;
    rewind(fp);
    bool ok = bytes && fread(bytes, 1, (size_t)size, fp) == (size_t)size;
    fclose(fp);
    int rc = ok ? plan_open_memory(plan, bytes, (size_t)size) : -1;
    free(bytes);
    return rc;
}

void plan_close(Plan *plan)
{
    for (int i = 0; i < plan->npaths; ++i) {
        free(plan->paths[i]);
    }
    for (int i = 0; i < plan->nmissions; ++i) {
        free(plan->missions[i].units);
    }
    free(plan->paths);
    free(plan->missions);
    free(plan->symbols);
    free(plan->data);
    memset(plan, 0, sizeof *plan);
}

void plan_empty(Plan *plan)
{
    for (int i = 0; i < plan->npaths; ++i) {
        free(plan->paths[i]);
    }
    for (int i = 0; i < plan->nmissions; ++i) {
        free(plan->missions[i].units);
        plan->missions[i].units = NULL;
        plan->missions[i].nunits = 0;
    }
    plan->npaths = 0;
}

bool plan_take_script(const Plan *plan, PlanPath *path, const uint32_t *labels,
                      const uint32_t *words, size_t size, int ntokens)
{
    PlanWaypoint *point = NULL;
    size_t at = 0;
    for (int i = 0; i < ntokens; ++i) {
        PlanToken token = {0};
        if (at >= size) {
            return false;
        }
        token.symbol = (uint16_t)words[at];
        token.nargs = (int)(words[at++] >> 16);
        if (token.nargs > PLAN_MAX_ARGS || (size_t)token.nargs > size - at) {
            return false;
        }
        for (int k = 0; k < token.nargs; ++k) {
            token.args[k] = (int32_t)words[at++];
        }
        int number = 0;
        for (int k = 1; !number && k <= PLAN_MAX_WAYPOINTS; ++k) {
            number = labels[k - 1] == token.symbol ? k : 0;
        }
        if (number) {
            if (number > path->npoints || path->points[number - 1].labelled) {
                return false;
            }
            point = &path->points[number - 1];
            point->labelled = true;
            point->label = token;
        } else if (point && point->ntokens < PLAN_MAX_TOKENS && token.symbol < plan->nsymbols) {
            point->tokens[point->ntokens++] = token;
        } else {
            return false;
        }
    }
    return true;
}

static size_t put_token(const PlanToken *token, unsigned id, uint32_t *words, size_t at,
                        size_t max)
{
    if (at + 1 + (size_t)token->nargs > max) {
        return max + 1;
    }
    words[at++] = id | (uint32_t)token->nargs << 16;
    for (int i = 0; i < token->nargs; ++i) {
        words[at++] = (uint32_t)token->args[i];
    }
    return at;
}

size_t plan_put_script(const Plan *plan, const PlanPath *path, const uint32_t *labels,
                       uint32_t *words, size_t max, int *ntokens)
{
    size_t at = 0;
    *ntokens = 0;
    for (int i = 0; i < path->npoints; ++i) {
        const PlanWaypoint *p = &path->points[i];
        if (!p->ntokens && !p->label.nargs && i > 0) {
            continue;
        }
        at = put_token(&p->label, labels[i], words, at, max);
        for (int k = 0; k < p->ntokens && at <= max; ++k) {
            if (p->tokens[k].symbol >= ru16(plan->data + 8)) {
                return 0; /* A name added to the table since it was loaded. */
            }
            at = put_token(&p->tokens[k], p->tokens[k].symbol, words, at, max);
        }
        if (at > max) {
            return 0;
        }
        *ntokens += 1 + p->ntokens;
    }
    return at;
}

/* Units are nodes. One node can appear in several missions. */
static bool same_path_elsewhere(const Plan *plan, int path, uint32_t node)
{
    for (int i = 0; i < plan->nmissions; ++i) {
        for (int j = 0; j < plan->missions[i].nunits; ++j) {
            const PlanUnit *u = &plan->missions[i].units[j];
            if (u->path == path && u->node != node) {
                return true;
            }
        }
    }
    return false;
}

int plan_path_users(const Plan *plan, int path)
{
    int users = 0;
    for (int i = 0; i < plan->nmissions; ++i) {
        for (int j = 0; j < plan->missions[i].nunits; ++j) {
            const PlanUnit *u = &plan->missions[i].units[j];
            bool counted = false;
            for (int a = 0; a <= i && !counted; ++a) {
                int end = a == i ? j : plan->missions[a].nunits;
                for (int b = 0; b < end && !counted; ++b) {
                    counted = plan->missions[a].units[b].node == u->node;
                }
            }
            users += u->path == path && !counted;
        }
    }
    return users;
}

static void set_unit_path(Plan *plan, uint32_t node, int path)
{
    for (int i = 0; i < plan->nmissions; ++i) {
        for (int j = 0; j < plan->missions[i].nunits; ++j) {
            PlanUnit *u = &plan->missions[i].units[j];
            if (u->node == node) {
                u->path = path;
                u->path_changed = true;
            }
        }
    }
    plan->modified = true;
}

static PlanPath *add_path(Plan *plan, const PlanPath *from)
{
    PlanPath **grown = realloc(plan->paths, ((size_t)plan->npaths + 1) * sizeof *grown);
    if (!grown) {
        return NULL;
    }
    plan->paths = grown;
    char name[24];
    int n = 0;
    do {
        snprintf(name, sizeof name, "plan%d", n++);
    } while (find_symbol(plan, name) >= 0);
    int id = add_symbol(plan, name);
    PlanPath *path = id < 0 ? NULL : malloc(sizeof *path);
    if (path) {
        *path = *from;
        path->symbol = (uint16_t)id;
        path->leaf = path->entry = 0;
        path->dirty = true;
        plan->paths[plan->npaths++] = path;
    }
    return path;
}

PlanPath *plan_edit_path(Plan *plan, int mission, int unit)
{
    PlanUnit *u = &plan->missions[mission].units[unit];
    if (u->path < 0) {
        return NULL;
    }
    PlanPath *path = plan->paths[u->path];
    if (same_path_elsewhere(plan, u->path, u->node)) {
        path = add_path(plan, path);
        if (path) {
            set_unit_path(plan, u->node, plan->npaths - 1);
        }
    }
    return path;
}

PlanPath *plan_new_path(Plan *plan, int mission, int unit, double x, double z)
{
    PlanUnit *u = &plan->missions[mission].units[unit];
    if (u->path >= 0 || u->locked || !plan->npaths) {
        return NULL;
    }
    PlanPath path = {.style = plan->paths[0]->style, .npoints = 1};
    path.points[0] = (PlanWaypoint){.x = x, .y = u->y, .z = z};
    PlanPath *added = add_path(plan, &path);
    if (added) {
        set_unit_path(plan, u->node, plan->npaths - 1);
    }
    return added;
}

static void touch(Plan *plan, PlanPath *path)
{
    path->dirty = plan->modified = true;
}

int plan_insert(Plan *plan, PlanPath *path, int index, double x, double z)
{
    if (index < 0 || index > path->npoints || path->npoints >= PLAN_EDIT_WAYPOINTS) {
        return -1;
    }
    double y = path->points[index ? index - 1 : 0].y;
    memmove(&path->points[index + 1], &path->points[index],
            (size_t)(path->npoints - index) * sizeof path->points[0]);
    path->points[index] = (PlanWaypoint){.x = x, .y = y, .z = z};
    ++path->npoints;
    touch(plan, path);
    return 0;
}

int plan_delete(Plan *plan, PlanPath *path, int index)
{
    if (index < 0 || index >= path->npoints || path->npoints < 2) {
        return -1;
    }
    --path->npoints;
    memmove(&path->points[index], &path->points[index + 1],
            (size_t)(path->npoints - index) * sizeof path->points[0]);
    touch(plan, path);
    return 0;
}

void plan_move(Plan *plan, PlanPath *path, int index, double x, double z)
{
    path->points[index].x = x;
    path->points[index].z = z;
    touch(plan, path);
}

static int command_index(const Plan *plan, const PlanWaypoint *point, const char *command)
{
    for (int i = 0; i < point->ntokens; ++i) {
        if (!strcmp(symbol(plan, point->tokens[i].symbol), command)) {
            return i;
        }
    }
    return -1;
}

bool plan_get(const Plan *plan, const PlanWaypoint *point, const char *command, int32_t *value)
{
    int i = command_index(plan, point, command);
    if (i >= 0 && value) {
        *value = point->tokens[i].nargs ? point->tokens[i].args[0] : 0;
    }
    return i >= 0;
}

int plan_set(Plan *plan, PlanPath *path, int index, const char *command, int nargs,
             int32_t value)
{
    PlanWaypoint *point = &path->points[index];
    int i = command_index(plan, point, command);
    int id = add_symbol(plan, command);
    if (id < 0 || (i < 0 && point->ntokens == PLAN_MAX_TOKENS)) {
        return -1;
    }
    if (i < 0) {
        i = point->ntokens++;
    }
    point->tokens[i] = (PlanToken){.symbol = (uint16_t)id, .nargs = nargs, .args = {value}};
    touch(plan, path);
    return 0;
}

void plan_clear(Plan *plan, PlanPath *path, int index, const char *command)
{
    PlanWaypoint *point = &path->points[index];
    int i = command_index(plan, point, command);
    if (i >= 0) {
        --point->ntokens;
        memmove(&point->tokens[i], &point->tokens[i + 1],
                (size_t)(point->ntokens - i) * sizeof point->tokens[0]);
        touch(plan, path);
    }
}

typedef struct {
    unsigned char *data;
    size_t size, cap;
    bool failed;
} Out;

/* Append zeroed space and return its offset. Pointers into the buffer
   are only valid until the next call. */
static uint32_t append(Out *out, size_t bytes)
{
    if (out->failed || out->size + bytes > 0x7fffffff) {
        out->failed = true;
        return 0;
    }
    if (out->size + bytes > out->cap) {
        size_t cap = (out->size + bytes) * 2;
        unsigned char *grown = realloc(out->data, cap);
        if (!grown) {
            out->failed = true;
            return 0;
        }
        out->data = grown;
        out->cap = cap;
    }
    uint32_t off = (uint32_t)out->size;
    memset(out->data + off, 0, bytes);
    out->size += bytes;
    return off;
}

static void append_token(Out *out, unsigned symbol_id, int nargs, const int32_t *args)
{
    uint32_t off = append(out, 4 + 4 * (size_t)nargs);
    if (!out->failed) {
        wu16(out->data + off, symbol_id);
        wu16(out->data + off + 2, (unsigned)nargs);
        for (int i = 0; i < nargs; ++i) {
            wu32(out->data + off + 4 + 4 * i, (uint32_t)args[i]);
        }
    }
}

static int32_t middle(const PlanPath *path, size_t field, double *reach)
{
    double lo = INFINITY, hi = -INFINITY;
    for (int i = 0; i < path->npoints; ++i) {
        double v = *(const double *)((const char *)&path->points[i] + field);
        lo = fmin(lo, v);
        hi = fmax(hi, v);
    }
    int32_t mid = (int32_t)lround((lo + hi) / 2);
    *reach = fmax(*reach, fmax(hi - mid, mid - lo));
    return mid;
}

/* Append the leaf, script and one-line mesh of a path, and fill in the
   placement at entry. */
static int write_path(Plan *plan, Out *out, const PlanPath *path, uint32_t entry)
{
    double reach = 0;
    int32_t x = middle(path, offsetof(PlanWaypoint, x), &reach);
    int32_t y = middle(path, offsetof(PlanWaypoint, y), &reach);
    int32_t z = middle(path, offsetof(PlanWaypoint, z), &reach);
    /* Same 14-bit range as the shipped files. */
    int exponent = 6;
    while (exponent > -20 && ldexp(reach, exponent) > 16383) {
        --exponent;
    }
    int n = path->npoints;
    uint32_t leaf = path->leaf ? path->leaf : append(out, LEAF);
    uint32_t lod = append(out, LOD);
    uint32_t vertices = append(out, 6 * ((size_t)n + 1));
    uint32_t face = append(out, FACE);
    uint32_t indices = append(out, 2 * (size_t)n);
    /* Token streams are read as words. */
    append(out, (4 - out->size % 4) % 4);
    uint32_t script = (uint32_t)out->size;
    int tokens = 0;
    for (int i = 0; i < n; ++i) {
        const PlanWaypoint *p = &path->points[i];
        if (!p->labelled && !p->ntokens && i > 0) {
            continue;
        }
        char name[16];
        snprintf(name, sizeof name, "V%d", i + 1);
        int id = add_symbol(plan, name);
        if (id < 0) {
            return -1;
        }
        append_token(out, (unsigned)id, p->label.nargs, p->label.args);
        for (int j = 0; j < p->ntokens; ++j) {
            append_token(out, p->tokens[j].symbol, p->tokens[j].nargs, p->tokens[j].args);
        }
        tokens += 1 + p->ntokens;
    }
    if (out->failed) {
        return -1;
    }
    unsigned char *d = out->data;
    const unsigned char *style = plan->data + path->style;
    const unsigned char *old = plan->data + ru32(style + 0x14);
    if (!path->leaf) {
        memcpy(d + leaf, style, LEAF);
        wu16(d + leaf + 2, path->symbol);
    }
    wu16(d + leaf + 6, (unsigned)tokens);
    wu32(d + leaf + 0x14, lod);
    wu32(d + leaf + 0x18, 0);
    wu32(d + leaf + 0x1c, 0);
    wu32(d + leaf + 0x20, script);

    memcpy(d + lod, old, LOD);
    wu16(d + lod + 0xc, (unsigned)n);
    wu16(d + lod + 0xe, (unsigned)exponent);
    wu32(d + lod + 0x10, vertices);
    wu32(d + lod + 0x18, face);
    for (int i = 0; i < n; ++i) {
        const PlanWaypoint *p = &path->points[n - 1 - i];
        wu16(d + vertices + 6 * i, (unsigned)lround(ldexp(p->x - x, exponent)));
        wu16(d + vertices + 6 * i + 2, (unsigned)lround(ldexp(p->y - y, exponent)));
        wu16(d + vertices + 6 * i + 4, (unsigned)lround(ldexp(p->z - z, exponent)));
        wu16(d + indices + 2 * i, (unsigned)i);
    }
    memcpy(d + vertices + 6 * n, plan->data + ru32(old + 0x10) + 6 * ru16(old + 0xc), 6);
    memcpy(d + face, plan->data + ru32(old + 0x18), FACE);
    wu32(d + face + 4, indices);
    wu16(d + face + 8, (unsigned)n);

    memset(d + entry, 0, CHILD);
    for (int i = 0; i < 3; ++i) {
        wu16(d + entry + 2 + 8 * i, 16384);
    }
    wu32(d + entry + 0x14, (uint32_t)x);
    wu32(d + entry + 0x18, (uint32_t)y);
    wu32(d + entry + 0x1c, (uint32_t)z);
    wu32(d + entry + 0x20, leaf);
    return 0;
}

/* Give a unit its own property block that names its path. Blocks can be
   shared between units, so the old one stays as it is. */
static int write_unit(Plan *plan, Out *out, const PlanUnit *unit)
{
    uint32_t start = ru32(plan->data + unit->node + 0x10);
    uint32_t off = start, name = 0;
    int count = ru16(plan->data + unit->node + 6);
    unsigned id = plan->paths[unit->path]->symbol;
    for (int i = 0; i < count; ++i) {
        PlanToken token;
        uint32_t next = read_token(plan, off, &token);
        if (!next) {
            return -1;
        }
        if (!name && !strcmp(symbol(plan, token.symbol), "path") && i + 1 < count) {
            name = next - start;
        }
        off = next;
    }
    int path = add_symbol(plan, "path");
    append(out, (4 - out->size % 4) % 4);
    uint32_t moved = append(out, off - start);
    if (path < 0 || out->failed) {
        return -1;
    }
    memcpy(out->data + moved, plan->data + start, off - start);
    if (name) {
        wu16(out->data + moved + name, id);
    } else {
        append_token(out, (unsigned)path, 0, NULL);
        append_token(out, id, 0, NULL);
        count += 2;
    }
    if (out->failed) {
        return -1;
    }
    wu16(out->data + unit->node + 6, (unsigned)count);
    wu32(out->data + unit->node + 0x10, moved);
    return 0;
}

unsigned char *plan_write(Plan *plan, size_t *size)
{
    Out out = {.data = malloc(plan->size), .size = plan->size, .cap = plan->size};
    if (!out.data) {
        return NULL;
    }
    memcpy(out.data, plan->data, plan->size);
    int added = 0;
    for (int i = 0; i < plan->npaths; ++i) {
        added += !plan->paths[i]->leaf;
    }
    uint32_t entry = 0;
    if (added) {
        /* Move ORDNANCE's child array to the end so it can grow. */
        const unsigned char *group = plan->data + plan->ordnance;
        size_t count = ru16(group + 4);
        uint32_t array = append(&out, (count + (size_t)added) * CHILD);
        if (out.failed || count + (size_t)added > 0xffff) {
            free(out.data);
            return NULL;
        }
        memcpy(out.data + array, plan->data + ru32(group + 12), count * CHILD);
        entry = array + (uint32_t)(count * CHILD);
        /* +8 counts all descendants, here and on the root. */
        uint32_t nodes[2] = {plan->ordnance, ru32(plan->data + 4)};
        for (int i = 0; i < 2; ++i) {
            wu32(out.data + nodes[i] + 8, ru32(plan->data + nodes[i] + 8) + (uint32_t)added);
        }
        wu16(out.data + plan->ordnance + 4, (unsigned)(count + (size_t)added));
        wu32(out.data + plan->ordnance + 12, array);
    }
    uint32_t old_array = ru32(plan->data + plan->ordnance + 12);
    uint32_t new_array = ru32(out.data + plan->ordnance + 12);
    int rc = 0;
    for (int i = 0; i < plan->npaths && rc == 0; ++i) {
        const PlanPath *path = plan->paths[i];
        if (!path->dirty) {
            continue;
        }
        uint32_t at = path->leaf ? path->entry - old_array + new_array : entry;
        entry += path->leaf ? 0 : CHILD;
        rc = write_path(plan, &out, path, at);
    }
    for (int i = 0; i < plan->nmissions && rc == 0; ++i) {
        for (int j = 0; j < plan->missions[i].nunits && rc == 0; ++j) {
            const PlanUnit *unit = &plan->missions[i].units[j];
            if (unit->path_changed) {
                rc = write_unit(plan, &out, unit);
            }
        }
    }
    if (rc == 0 && plan->nsymbols != ru16(plan->data + 8)) {
        uint32_t table = append(&out, plan->nsymbols);
        if (!out.failed) {
            memcpy(out.data + table, plan->symbols, plan->nsymbols);
            wu16(out.data + 8, (unsigned)plan->nsymbols);
            wu32(out.data + 10, table);
        }
    }
    if (rc != 0 || out.failed) {
        fprintf(stderr, "cannot write the plan\n");
        free(out.data);
        return NULL;
    }
    *size = out.size;
    return out.data;
}

int plan_save(Plan *plan, const char *path)
{
    size_t size;
    unsigned char *bytes = plan_write(plan, &size);
    size_t length = strlen(path) + 5;
    char *temporary = malloc(length);
    int rc = -1;
    if (bytes && temporary) {
        snprintf(temporary, length, "%s.tmp", path);
        FILE *fp = fopen(temporary, "wb");
        if (fp) {
            bool ok = fwrite(bytes, 1, size, fp) == size;
            ok = fclose(fp) == 0 && ok;
            if (ok && rename(temporary, path) == 0) {
                plan->modified = false;
                rc = 0;
            } else {
                remove(temporary);
            }
        }
        if (rc != 0) {
            fprintf(stderr, "cannot write %s\n", path);
        }
    }
    free(temporary);
    free(bytes);
    return rc;
}

void plan_ground(const char *mission, unsigned char rgb[3])
{
    /* Set by the scenario class with the number of the mission (FUN_10032df0 in
     * A10Sim.dll), for the Mac's by pe32_theater.c. */
    static const struct { const char *name; unsigned char rgb[3]; } grounds[] = {
        {"net14", {0x9e, 0x9e, 0x70}}, {"net16", {0x33, 0x59, 0x1b}}, {"net17", {0x49, 0x80, 0x27}},
        {"miss18", {0x9e, 0x9e, 0x70}}, {"miss19", {0x9e, 0x9e, 0x70}},
        {"miss20", {0x9e, 0x9e, 0x70}}, {"miss21", {0x9e, 0x9e, 0x70}},
        {"germny1", {0x3e, 0x6c, 0x21}}, {"germny", {0x3a, 0x66, 0x1f}},
        {"redflg", {0x92, 0x92, 0x60}}};
    static const unsigned char sea[3] = {0x00, 0x42, 0x52};
    memcpy(rgb, sea, sizeof sea);
    for (size_t i = 0; i < sizeof grounds / sizeof *grounds; ++i) {
        if (!strncmp(mission, grounds[i].name, strlen(grounds[i].name))) {
            memcpy(rgb, grounds[i].rgb, sizeof sea);
            return;
        }
    }
}
