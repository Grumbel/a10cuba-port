/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

/* Without arguments: edit a synthetic mission. With database files: rewrite
   every path of each and compare it after reading it back. */
#include "live_plan.h"
#include "mission_plan.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

#define CHECK(cond) do { if (!(cond)) { \
    fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } } while (0)

static unsigned char buf[4096];
static size_t used;
static const char syms[] = "root\0WORLD\0ORDNANCE\0miss0\0u1\0u2\0u3\0p1\0chit\0path\0"
                           "V1\0V3\0alt\0land\0a10\0side\0skipTo";

static int sid(const char *name)
{
    for (size_t i = 0; i < sizeof syms; i += strlen(syms + i) + 1) {
        if (!strcmp(syms + i, name)) {
            return (int)i;
        }
    }
    abort();
}

static void w16(size_t at, int v)
{
    buf[at] = (unsigned char)v;
    buf[at + 1] = (unsigned char)(v >> 8);
}

static void w32(size_t at, long v)
{
    w16(at, (int)(v & 0xffff));
    w16(at + 2, (int)(v >> 16 & 0xffff));
}

static size_t put(size_t bytes)
{
    size_t at = used;
    used += bytes;
    return at;
}

static size_t token(const char *name, int nargs, int arg)
{
    size_t at = put(4 + 4 * (size_t)nargs);
    w16(at, sid(name));
    w16(at + 2, nargs);
    if (nargs) {
        w32(at + 4, arg);
    }
    return at;
}

static size_t group(const char *name, int children, size_t *array)
{
    size_t at = put(0x20);
    buf[at] = 1;
    w16(at + 2, sid(name));
    w16(at + 4, children);
    *array = put(0x24 * (size_t)children);
    w32(at + 12, (long)*array);
    return at;
}

static void place(size_t entry, size_t node, int x, int z)
{
    for (int i = 0; i < 3; ++i) {
        w16(entry + 2 + 8 * (size_t)i, 16384);
    }
    w32(entry + 0x14, x);
    w32(entry + 0x1c, z);
    w32(entry + 0x20, (long)node);
}

static void props(size_t node, size_t at, int count)
{
    w32(node + 0x10, (long)at);
    w16(node + 6, count);
}

static void build(void)
{
    size_t roots, world, ord, miss, none;
    memset(buf, 0, sizeof buf);
    used = 0x14;
    size_t root = group("root", 2, &roots);
    size_t w = group("WORLD", 1, &world);
    size_t o = group("ORDNANCE", 1, &ord);
    size_t m = group("miss0", 3, &miss);
    size_t u1 = group("u1", 0, &none);
    size_t u2 = group("u2", 0, &none);
    size_t u3 = group("u3", 0, &none);
    place(roots, w, 0, 0);
    place(roots + 0x24, o, 0, 0);
    place(world, m, 1000, 2000);
    place(miss, u1, 10, 20);
    place(miss + 0x24, u2, 30, 40);
    place(miss + 0x48, u3, 50, 60);
    w32(root + 8, 7);
    w32(o + 8, 1);

    size_t t = token("side", 1, 3);
    props(m, t, 1);
    t = token("chit", 0, 0);
    token("a10", 0, 0);
    token("path", 0, 0);
    token("p1", 0, 0);
    props(u1, t, 4);
    props(u2, t, 4);
    props(u3, t, 2);

    size_t leaf = put(0x24);
    place(ord, leaf, 5000, 6000);
    buf[leaf] = 2;
    w16(leaf + 2, sid("p1"));
    w32(leaf + 0xc, 264000);
    size_t lod = put(0x1c);
    w32(leaf + 0x14, (long)lod);
    buf[lod] = 3;
    w32(lod + 8, 264000);
    w16(lod + 0xc, 3);
    w16(lod + 0xe, -2);
    w16(lod + 0x14, 1);
    w16(lod + 0x16, 1);
    size_t v = put(24);
    w32(lod + 0x10, (long)v);
    w16(v + 4, -50);    /* the last waypoint comes first */
    w16(v + 6, 100);
    w16(v + 10, 50);
    w16(v + 12, -100);
    w16(v + 20, 16384);
    size_t f = put(0x12);
    w32(lod + 0x18, (long)f);
    w16(f + 8, 3);
    size_t i = put(6);
    w32(f + 4, (long)i);
    w16(i + 2, 1);
    w16(i + 4, 2);
    t = token("V1", 0, 0);
    token("alt", 1, 800);
    token("V3", 0, 0);
    token("land", 0, 0);
    w32(leaf + 0x20, (long)t);
    w16(leaf + 6, 4);

    size_t s = put(sizeof syms);
    memcpy(buf + s, syms, sizeof syms);
    w32(0, 0x1a4f92ed);
    w32(4, (long)root);
    w16(8, (int)sizeof syms);
    w32(10, (long)s);
}

static void compare(const PlanPath *a, const PlanPath *b, double tolerance)
{
    CHECK(a->npoints == b->npoints);
    for (int i = 0; i < a->npoints && i < b->npoints; ++i) {
        const PlanWaypoint *p = &a->points[i], *q = &b->points[i];
        CHECK(fabs(p->x - q->x) <= tolerance && fabs(p->y - q->y) <= tolerance &&
              fabs(p->z - q->z) <= tolerance);
        CHECK(p->ntokens == q->ntokens);
        CHECK(!memcmp(p->tokens, q->tokens, sizeof p->tokens));
        CHECK(p->label.nargs == q->label.nargs && p->label.args[0] == q->label.args[0]);
    }
}

static int reopen(Plan *plan, Plan *again)
{
    size_t size;
    unsigned char *bytes = plan_write(plan, &size);
    int rc = bytes ? plan_open_memory(again, bytes, size) : -1;
    free(bytes);
    CHECK(rc == 0);
    return rc;
}

static void synthetic(void)
{
    Plan plan, again;
    int32_t value;
    build();
    if (plan_open_memory(&plan, buf, used) != 0) {
        CHECK(!"open");
        return;
    }
    CHECK(plan.nmissions == 1 && plan.npaths == 1);
    PlanMission *m = &plan.missions[0];
    CHECK(m->nunits == 3 && !strcmp(m->name, "miss0"));
    CHECK(m->units[0].x == 1010 && m->units[0].z == 2020 && m->units[0].side == 3);
    CHECK(m->units[2].path == -1 && !strcmp(m->units[2].brain, "a10"));
    CHECK(plan_path_users(&plan, 0) == 2);
    CHECK(plan.paths[0]->points[1].x == 5400 && plan.paths[0]->points[1].z == 6200);
    CHECK(plan.paths[0]->points[0].x == 4600 && plan.paths[0]->points[2].z == 5800);

    /* No edits: the same bytes. */
    size_t size;
    unsigned char *bytes = plan_write(&plan, &size);
    CHECK(bytes && size == used && !memcmp(bytes, buf, size));
    free(bytes);

    /* A shared path is copied for the unit being edited. */
    PlanPath *path = plan_edit_path(&plan, 0, 0);
    CHECK(path && plan.npaths == 2 && m->units[0].path == 1 && m->units[1].path == 0);
    CHECK(plan_edit_path(&plan, 0, 0) == path && plan.npaths == 2);
    plan_move(&plan, path, 0, -900000, 1234);
    CHECK(plan_insert(&plan, path, 2, 700, 800) == 0);
    CHECK(plan_set(&plan, path, 2, "vel", 1, 300) == 0);
    CHECK(plan_set(&plan, path, 0, "alt", 1, 1500) == 0);
    CHECK(plan_get(&plan, &path->points[3], "land", NULL));
    CHECK(plan_set(&plan, path, 1, "alt", 1, 9) == 0);
    plan_clear(&plan, path, 1, "alt");
    CHECK(!plan_get(&plan, &path->points[1], "alt", NULL));

    PlanPath *fresh = plan_new_path(&plan, 0, 2, 111, 222);
    CHECK(fresh && !plan_new_path(&plan, 0, 2, 0, 0));
    CHECK(plan_insert(&plan, fresh, 1, 333, 444) == 0);
    CHECK(plan_delete(&plan, path, 9) != 0);

    if (reopen(&plan, &again) == 0) {
        CHECK(again.npaths == 3);
        compare(plan.paths[0], again.paths[0], 0);
        const PlanUnit *u = again.missions[0].units;
        CHECK(u[0].path > 0 && u[1].path == 0 && u[2].path > 0 && u[0].path != u[2].path);
        const PlanPath *a = again.paths[u[0].path];
        CHECK(a->npoints == 4);
        CHECK(fabs(a->points[0].x + 900000) < 33 && fabs(a->points[2].x - 700) < 33);
        CHECK(plan_get(&again, &a->points[0], "alt", &value) && value == 1500);
        CHECK(plan_get(&again, &a->points[2], "vel", &value) && value == 300);
        CHECK(plan_get(&again, &a->points[3], "land", NULL));
        const PlanPath *n = again.paths[u[2].path];
        CHECK(n->npoints == 2 && fabs(n->points[1].z - 444) < 1);
        /* Edit the edited file once more. */
        Plan third;
        path = plan_edit_path(&again, 0, 2);
        CHECK(path && plan_delete(&again, path, 0) == 0 && plan_delete(&again, path, 0) != 0);
        if (reopen(&again, &third) == 0) {
            CHECK(third.paths[third.missions[0].units[2].path]->npoints == 1);
        }
        plan_close(&third);
    }
    plan_close(&again);
    for (int i = path ? 4 : 0; i < 40; ++i) {
        plan_insert(&plan, plan.paths[1], 0, i, i);
    }
    CHECK(plan.paths[1]->npoints == PLAN_EDIT_WAYPOINTS);
    plan_close(&plan);

    for (size_t cut = 0; cut < used; cut += 7) {
        if (plan_open_memory(&plan, buf, cut) == 0) {
            plan_close(&plan);
        }
    }
}

/* Reports of a running mission, and an edited path on its way back. */
static void running(void)
{
    static struct live_plan live;
    static uint32_t report[512], order[LIVE_ORDER_LIMIT];
    Plan plan;
    size_t n = LIVE_HEAD;
    int32_t value;
    if (plan_open_memory(&plan, buf, used) != 0) {
        CHECK(!"open");
        return;
    }
    plan_empty(&plan);
    CHECK(plan.npaths == 0 && plan.missions[0].nunits == 0);
    report[LIVE_DONE] = 7;
    report[LIVE_SYMBOLS] = plan.nsymbols + 100;     /* with the simulator's own */
    report[LIVE_SPEED] = 2;
    for (int i = 0; i < LIVE_POINT_LIMIT; ++i) report[LIVE_LABELS + i] = plan.nsymbols + (uint32_t)i;
    report[LIVE_LABELS] = (uint32_t)sid("V1");
    report[LIVE_LABELS + 2] = (uint32_t)sid("V3");
    for (int i = 0; i < 2; ++i) {
        uint32_t *u = report + n;
        u[LIVE_NUMBER] = 40 + (uint32_t)i;
        u[LIVE_FLAGS] = i ? LIVE_EDITABLE : 0;
        u[LIVE_X] = (uint32_t)-5000;
        u[LIVE_AHEAD_X] = 16384;
        memcpy(u + LIVE_NAME, "a10", 4);
        n += LIVE_UNIT_WORDS;
        if (!i) continue;
        u[LIVE_CURRENT] = 2;
        u[LIVE_POINTS] = 3;
        u[LIVE_TOKENS] = 4;
        u[LIVE_SCRIPT_WORDS] = 5;
        for (int k = 0; k < 9; ++k) report[n++] = (uint32_t)(k * 10 - 40);
        report[n++] = (uint32_t)sid("V1");
        report[n++] = (uint32_t)sid("alt") | 1u << 16;
        report[n++] = 800;
        report[n++] = (uint32_t)sid("V3");
        report[n++] = (uint32_t)sid("land");
    }
    CHECK(live_plan_read(&live, &plan, 0, report, n, 2));
    CHECK(live.done == 7 && live.speed == 2 && live.scripts);
    const PlanMission *m = &plan.missions[0];
    CHECK(m->nunits == 2 && m->units[0].path == -1 && m->units[1].path == 1 && !m->units[1].locked);
    CHECK(m->units[0].x == -5000 && live.units[0].ahead_x == 1 && !strcmp(m->units[1].brain, "a10"));
    PlanPath *path = plan.paths[1];
    CHECK(path->npoints == 3 && path->points[1].z == 10);
    CHECK(plan_get(&plan, &path->points[0], "alt", &value) && value == 800);
    CHECK(plan_get(&plan, &path->points[2], "land", NULL));

    /* Unchanged, the same words go back. */
    CHECK(live_plan_write(&live, &plan, path, 2, order) == 3 + 9 + 5);
    CHECK(order[0] == 2 && order[1] == 3 && order[2] == 4);
    CHECK(!memcmp(order + 3, report + n - 14, 14 * sizeof *order));
    /* A waypoint that the database has no name for. */
    CHECK(plan_insert(&plan, path, 1, 1, 2) == 0 && plan_set(&plan, path, 1, "alt", 1, 90) == 0);
    size_t size = live_plan_write(&live, &plan, path, 3, order);
    CHECK(size == 3 + 12 + 3 + 2 + 2 + 0 + 0 || size == 3 + 12 + 3 + 3 + 2);
    bool named = false;
    for (size_t i = 15; i < size; ++i) named |= (order[i] & 0xffff) == plan.nsymbols + 1u;
    CHECK(named);

    /* Damaged reports change nothing. */
    for (size_t cut = 0; cut < n; ++cut) CHECK(!live_plan_read(&live, &plan, 0, report, cut, 2));
    CHECK(!live_plan_read(&live, &plan, 0, report, n, 3));
    report[LIVE_HEAD + LIVE_POINTS] = 0xffffffff;
    CHECK(!live_plan_read(&live, &plan, 0, report, n, 2));
    CHECK(m->nunits == 2 && path->npoints == 4);
    report[LIVE_HEAD + LIVE_POINTS] = 0;
    /* Commands from another database: the path can be seen only. */
    report[n - 1] = plan.nsymbols + 60u;
    CHECK(live_plan_read(&live, &plan, 0, report, n, 2) && m->units[1].locked);
    plan_close(&plan);
}

static void real(const char *file)
{
    Plan plan, again;
    if (plan_open(&plan, file) != 0) {
        CHECK(!"open");
        return;
    }
    for (int i = 0; i < plan.npaths; ++i) {
        plan.paths[i]->dirty = true;
    }
    if (reopen(&plan, &again) == 0) {
        CHECK(plan.npaths == again.npaths);
        for (int i = 0; i < plan.npaths && i < again.npaths; ++i) {
            double reach = 0;
            for (int j = 0; j < plan.paths[i]->npoints; ++j) {
                reach = fmax(reach, hypot(plan.paths[i]->points[j].x - plan.paths[i]->points[0].x,
                                          plan.paths[i]->points[j].z - plan.paths[i]->points[0].z));
            }
            compare(plan.paths[i], again.paths[i], 1 + reach / 8191);
        }
        plan_close(&again);
    }
    int units = 0, with = 0;
    for (int i = 0; i < plan.nmissions; ++i) {
        for (int j = 0; j < plan.missions[i].nunits; ++j) {
            ++units;
            with += plan.missions[i].units[j].path >= 0;
        }
    }
    printf("%s: %d missions, %d units, %d with one of %d paths\n", file, plan.nmissions,
           units, with, plan.npaths);
    plan_close(&plan);
}

/* As in the scenario classes. */
static void check_ground(void)
{
    static const struct { const char *name; unsigned char rgb[3]; } wanted[] = {
        {"miss0", {0, 0x42, 0x52}}, {"miss1", {0, 0x42, 0x52}}, {"miss18", {0x9e, 0x9e, 0x70}},
        {"net14", {0x9e, 0x9e, 0x70}}, {"net15", {0, 0x42, 0x52}}, {"net16", {0x33, 0x59, 0x1b}},
        {"germny0", {0x3a, 0x66, 0x1f}}, {"germny1", {0x3e, 0x6c, 0x21}},
        {"redflg2", {0x92, 0x92, 0x60}}, {"qs0", {0, 0x42, 0x52}}};
    for (size_t i = 0; i < sizeof wanted / sizeof *wanted; ++i) {
        unsigned char rgb[3];
        plan_ground(wanted[i].name, rgb);
        CHECK(!memcmp(rgb, wanted[i].rgb, sizeof rgb));
    }
}

int main(int argc, char **argv)
{
    check_ground();
    synthetic();
    running();
    for (int i = 1; i < argc; ++i) {
        real(argv[i]);
    }
    return failures != 0;
}
