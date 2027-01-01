/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "pe32_theater.h"

#define GRASS 0x3a, 0x66, 0x1f, 3
#define DESERT 0x92, 0x92, 0x60, 5
#define SEA 0x00, 0x42, 0x52, 1

static const struct a10_scenario scenarios[] = {
    {A10_GERMANY, 0, 0x156c60, GRASS, 0, 0, 10, 0xeaab},
    {A10_GERMANY, 1, 0x1da9c0, 0x3e, 0x6c, 0x21, 3, 1, 0, 7, 0x11c7},
    {A10_GERMANY, 2, 0x324330, GRASS, 0, 0, 5, 0x071c},
    {A10_GERMANY, 3, 0x13c680, GRASS, 0, 0, 8, 0x31c7},
    {A10_GERMANY, 4, 0x38dab0, GRASS, 1, 0xb4, 22, 0xee39},
    {A10_GERMANY, 5, 0x01a5e0, GRASS, 0, 0, 15, 0xce39},
    {A10_GERMANY, 6, 0x20f580, GRASS, 0, 0, 7, 0x5555},
    {A10_GERMANY, 7, 0x1f4fa0, GRASS, 0, 0, 12, 0x5555},
    {A10_RED_FLAG, 0, 0x229b60, DESERT, 0, 0, 10, 0xeaab},
    {A10_RED_FLAG, 1, 0x229b60, DESERT, 0, 0, 10, 0xeaab},
    {A10_RED_FLAG, 2, 0x38dab0, DESERT, 0, 0, 10, 0xeaab},
    {A10_RED_FLAG, 3, 0x229b60, DESERT, 0, 0, 10, 0xeaab},
    {A10_QUICK_START, 0, 0x1da9c0, SEA, 0, 0, 5, 0xeaab},
    {A10_QUICK_START, 1, 0x1da9c0, SEA, 1, 0, 12, 0x1555},
};

const struct a10_scenario *a10_scenario_find(const char *name)
{
    static const struct { const char *prefix; int theater; } theaters[] = {
        {"germny", A10_GERMANY}, {"redflg", A10_RED_FLAG}, {"qs", A10_QUICK_START}};
    unsigned i, j;
    for (i = 0; i < sizeof theaters / sizeof *theaters; ++i) {
        const char *p = theaters[i].prefix, *n = name;
        while (*p && *p == *n) ++p, ++n;
        if (*p || *n < '0' || *n > '9' || n[1]) continue;
        for (j = 0; j < sizeof scenarios / sizeof *scenarios; ++j) {
            if (scenarios[j].theater == theaters[i].theater &&
                scenarios[j].number == *n - '0') {
                return &scenarios[j];
            }
        }
    }
    return 0;
}

int a10_scenario_verdict(const struct a10_scenario *scenario,
                         const struct a10_tally *t)
{
    int i;
    if (scenario->theater == A10_GERMANY) {
        switch (scenario->number) {
        case 0:
            return t->dead[1] == 6;
        case 1:
            return t->alive[2] + t->dead[2] ? -1 : t->dead[1] > 0;
        case 2:
            return t->taxiing ? -1 : t->dead[1] == 5;
        case 3:
            return t->stopped ? -1 : !t->alive[1] && !t->alive[2];
        case 4:
            if (!t->alive[1] || t->alive[2] < 2) return -1;
            return t->alive[2] == 2 && t->passed == t->alive[3];
        case 5:
            return !t->alive[1] && t->landed > 0;
        case 6:
            return !t->alive[1] ? -1 : t->stopped > 1;
        case 7:
            if (!t->buildings) return -1;
            return t->alive[1] < 3 && !t->alive[2];
        }
    } else if (scenario->theater == A10_RED_FLAG) {
        switch (scenario->number) {
        case 0:
            for (i = 1; i <= 5; ++i) {
                if (!t->dead[i]) return 0;
            }
            return 1;
        case 1:
            return t->climbed > 0;
        case 3:
            return t->dead[1] + t->dead[2] == 2;
        }
    }
    return 0;   /* Quick Start has no goal; Red Flag 2 uses Cuba's own test */
}

#if defined(__i386__)

#define THISCALL __attribute__((thiscall))
#define VTABLE_SLOTS 26         /* the next table starts there */
#define SCENARIO_SIZE 0x380u    /* 0x37c, and 4 bytes for Cuba's Red Flag 2 */
#define KILLED 0x10000u

/* An address in A10Sim.dll as it appears in a disassembly. */
static pe32_u8 *dll;
#define AT(va) (dll + ((va) - 0x10000000u))
#define S16(p) (*(short *)(p))
#define S32(p) (*(int *)(p))
#define PTR(p) (*(pe32_u8 **)(p))

#define SIM_INFO PTR(AT(0x100b11ccu))
#define DATABASE PTR(AT(0x100b1ab8u))

static const struct a10_scenario *active;
static struct a10_tally counted;
static pe32_u32 vtable[VTABLE_SLOTS];
static void *(*create_original)(pe32_u32 id);

/* Germany 5: aircraft seen at rest on the target airfield. Germany 7: the
 * buildings of the town, by position in the scene graph. */
static int place_count, buildings_known;
static pe32_u32 places[32];

static void remember(pe32_u32 ordinal)
{
    if (place_count < (int)(sizeof places / sizeof *places)) {
        places[place_count++] = ordinal;
    }
}

/* The simulator's distance estimate: longest axis plus a quarter of the
 * others. */
static int near(const int *a, const int *b, int limit)
{
    unsigned d[3], longest = 0, sum = 0;
    int i;
    for (i = 0; i < 3; ++i) {
        d[i] = a[i] < b[i] ? (unsigned)b[i] - (unsigned)a[i]
                           : (unsigned)a[i] - (unsigned)b[i];
        if (d[i] >= 0x10000000u) return 0;
        if (d[i] > longest) longest = d[i];
        sum += d[i];
    }
    return longest + (sum - longest) / 4 < (unsigned)limit;
}

static int height(pe32_u8 *object)
{
    return ((int (THISCALL *)(void *))PTR(PTR(object) + 0x44))(object);
}

static int landed(pe32_u8 *scenario, pe32_u8 *plane)
{
    static const int airfield[3] = {0x44c45d, 0x37, -0x4d1c6};
    const int *position = (const int *)(plane + 0x24);
    pe32_u32 ordinal = *(pe32_u32 *)(plane + 0x40);
    pe32_u8 *base;
    int i;
    for (i = 0; i < place_count && places[i] != ordinal; ++i) {}
    if (i == place_count) {
        if (!near(position, airfield, 0x19c80)) return 0;
        remember(ordinal);
    }
    if (S16(plane + 0x248) >= S16(AT(0x100be1d8u)) || height(plane) >= 250) {
        return 0;
    }
    base = ((pe32_u8 *(*)(const int *, int))AT(0x1007baa0u))(position, 0x19c80);
    return base && !((short (THISCALL *)(void *, int, int))vtable[5])(
        scenario, (*(pe32_u32 *)(plane + 0x88) >> 7) & 15,
        (*(pe32_u32 *)(base + 0x88) >> 7) & 15);
}

static int find_building(pe32_u8 *proto, pe32_u32 ordinal, pe32_u8 *stack, void *data)
{
    static const char *const names[] = {"bldg2", "bldg4", "bldg6", "bldg7"};
    static const int town[3] = {-0x2e44d3, 0, -0x2ac228};
    pe32_u16 name = *(pe32_u16 *)(proto + 2);
    int matrix[8];
    unsigned i;
    (void)data;
    for (i = 0; i < 4; ++i) {
        if (((pe32_u16 (THISCALL *)(void *, const char *))AT(0x1001db40u))(
                DATABASE, names[i]) == name) {
            ((void (THISCALL *)(void *, int *))AT(0x1001d790u))(stack, matrix);
            if (near(matrix + 5, town, 0x4e20)) remember(ordinal);
            return 1;
        }
    }
    return 0;
}

static int standing_buildings(void)
{
    int i, standing = 0;
    if (!buildings_known) {
        buildings_known = 1;
        ((void (THISCALL *)(void *, void *, void *, int))AT(0x1001e050u))(
            DATABASE, (void *)find_building, 0, 0);
    }
    for (i = 0; i < place_count; ++i) {
        standing += !((short (*)(pe32_u32))AT(0x10047130u))(places[i]);
    }
    return standing;
}

static void THISCALL check_win(pe32_u8 *scenario)
{
    struct a10_tally t;
    int count = S16(AT(0x100be620u)), i, verdict;
    pe32_u8 *token = PTR(AT(0x100be624u));
    const short *types = (const short *)AT(0x100be238u);
    for (i = 0; i < (int)(sizeof t / sizeof(int)); ++i) ((int *)&t)[i] = 0;
    for (; count > 0; --count, token += 6) {
        pe32_u8 *object = ((pe32_u8 *(THISCALL *)(void *, pe32_u32))AT(0x1001dc30u))(
            DATABASE, *(pe32_u32 *)token);
        int type = 0, dead = !object || (*(pe32_u32 *)(object + 0xc) & KILLED);
        while (type < A10_TOKENS && types[type] != S16(token + 4)) ++type;
        if (type == A10_TOKENS) continue;
        ++(dead ? t.dead : t.alive)[type];
        if (active->theater == A10_RED_FLAG) {
            if (active->number == 1 && type == 1 && object) {
                t.climbed += height(object) > 2000;
            }
            continue;
        }
        if (dead) continue;
        switch (active->number) {
        case 2:
            t.taxiing += type == 1 && (object[0x282] & 0x7f) == 2;
            break;
        case 3:
        case 6:
            t.stopped += type == 1 && !S16(object + 0xd6);
            break;
        case 4:
            if (type == 3 && PTR(object + 0xbc)) {
                const int *path = (const int *)PTR(object + 0xbc);
                t.passed += path[0] && (path[0] - path[1]) / 12 > 4;
            }
            break;
        case 5:
            if (type == 2) t.landed += landed(scenario, object);
            break;
        }
    }
    if (active->theater == A10_GERMANY && active->number == 7) {
        t.buildings = standing_buildings();
    }
    counted = t;
    verdict = a10_scenario_verdict(active, &t);
    if (verdict) {
        ((void (THISCALL *)(void *, int))AT(0x1002fb30u))(scenario, verdict > 0);
    }
}

/* Red Flag 3 is a dogfight: every other side is hostile. */
static int THISCALL enemies(void *scenario, short a, short b)
{
    (void)scenario;
    return a != b;
}

static int THISCALL friends(void *scenario, short a, short b)
{
    (void)scenario;
    return a == b;
}

/* Training missions are not scored. */
static void THISCALL no_scoring(void *scenario, int points, void *object)
{
    (void)scenario;
    (void)points;
    (void)object;
}

/* Replaces the call that turns the number in the name of the mission group
 * into a scenario. That code leaves the name in EDX. */
static void *__attribute__((regparm(2), used)) create_scenario(
    pe32_u32 unused, const char *name, pe32_u32 id)
{
    pe32_u8 *scenario, *info = SIM_INFO;
    const pe32_u32 *base;
    int i;
    (void)unused;
    active = a10_scenario_find(name);
    if (!active) return create_original(id);
    scenario = ((pe32_u8 *(*)(pe32_u32))AT(0x1008e010u))(SCENARIO_SIZE);
    if (!scenario) return 0;
    place_count = buildings_known = 0;
    counted = (struct a10_tally){.taxiing = 0};
    ((void (THISCALL *)(void *))AT(0x1002ebb0u))(scenario);
    *(pe32_u32 *)(scenario + 0x37c) = 0;
    base = *(const pe32_u32 **)scenario;
    for (i = 0; i < VTABLE_SLOTS; ++i) vtable[i] = base[i];
    if (active->theater == A10_RED_FLAG) vtable[18] = (pe32_u32)no_scoring;
    if (active->theater == A10_RED_FLAG && active->number == 2) {
        vtable[0] = (pe32_u32)AT(0x10079ba0u);
    } else if (active->theater != A10_QUICK_START) {
        vtable[0] = (pe32_u32)check_win;
    }
    if (active->theater == A10_RED_FLAG && active->number == 3) {
        vtable[5] = (pe32_u32)enemies;
        vtable[6] = (pe32_u32)friends;
    }
    *(pe32_u32 **)scenario = vtable;
    S32(info + 0x4e) = active->time;
    ((void *(*)(void *, int, int, int))AT(0x1006da50u))(
        scenario + 0x12, active->red, active->green, active->blue);
    scenario[0x33e] = active->ground;
    S16(scenario + 0x35a) = active->clouds;
    S16(scenario + 0x360) = 0;
    if (active->haze) S16(scenario + 0x276) = active->haze;
    ((void (THISCALL *)(void *, int, int))AT(0x100306a0u))(
        scenario, active->knots * 270 / S16(info + 0x44), active->wind);
    ((void (THISCALL *)(void *))AT(0x1002fb70u))(scenario);
    return scenario;
}

/* For the view ahead the simulator wants the cockpit shell "a10cpito14". It is
 * a single triangle behind the panel, but without a shell nobody learns how the
 * cockpit is turned, and there is none in 3D. The Mac databases do not have it,
 * so this is a copy, laid out as in the file (docs/mission-format.md). */
static void *forward_shell(pe32_u32 argument)
{
    static short points[] = {0, 0x80a, 0x3840, 0x10, 0x82a, 0x3840, -0x10, 0x82a, 0x3840,
                             0, 0, 0x4000 /* normal */};
    static pe32_u16 corners[] = {0, 1, 2};
    static pe32_u32 leaf[9], mesh[7];
    static pe32_u16 face[9];
    enum { LEAF = 2, MESH = 3, HAS_ADDRESSES = 0x100, RANGE = 100000 };
    pe32_u32 name = ((pe32_u16 (THISCALL *)(void *, const char *))AT(0x1001db40u))(
        DATABASE, "a10cpito4");
    leaf[0] = LEAF | HAS_ADDRESSES | name << 16;
    leaf[2] = 0x38d;
    leaf[3] = leaf[4] = RANGE;
    leaf[5] = (pe32_u32)mesh;
    mesh[0] = MESH | HAS_ADDRESSES | name << 16;
    mesh[2] = RANGE;
    mesh[3] = 3 | 4 << 16;      /* corners, exponent */
    mesh[4] = (pe32_u32)points;
    mesh[5] = 1 << 16;          /* faces */
    mesh[6] = (pe32_u32)face;
    face[0] = 5;
    face[2] = (pe32_u16)(pe32_u32)corners;
    face[3] = (pe32_u16)((pe32_u32)corners >> 16);
    face[4] = 3;
    return ((void *(__attribute__((stdcall)) *)(void *, pe32_u32))AT(0x1001e2b0u))(
        leaf, argument);
}

static void *THISCALL create_shell(void *database, pe32_u32 name, pe32_u32 argument)
{
    void *shell = ((void *(THISCALL *)(void *, pe32_u32, pe32_u32))AT(0x1001e2d0u))(
        database, name, argument);
    return shell ? shell : forward_shell(argument);
}

int pe32_theater_install(pe32_u8 *image, pe32_u32 size)
{
    /* push esi; call 0x10032df0; add esp,4 */
    static const pe32_u8 expected[] = {0x56, 0xe8, 0x7d, 0x85, 0x00, 0x00,
                                       0x83, 0xc4, 0x04};
    /* mov ecx,edi; call 0x1001e2d0; mov [0x100b1208],eax */
    static const pe32_u8 expected_shell[] = {0x8b, 0xcf, 0xe8, 0x11, 0xfe, 0x00, 0x00, 0xa3};
    const pe32_u32 site = 0x2a86d, shell_site = 0xe4b8;
    pe32_u32 i;
    if (size < site + sizeof expected) return -1;
    for (i = 0; i < sizeof expected; ++i) {
        if (image[site + i] != expected[i]) return -1;
    }
    for (i = 0; i < sizeof expected_shell; ++i) {
        if (image[shell_site + i] != expected_shell[i]) return -1;
    }
    dll = image;
    create_original = (void *(*)(pe32_u32))AT(0x10032df0u);
    *(pe32_u32 *)(image + site + 2) =
        (pe32_u32)create_scenario - (pe32_u32)(image + site + 6);
    *(pe32_u32 *)(image + shell_site + 3) =
        (pe32_u32)create_shell - (pe32_u32)(image + shell_site + 7);
    return 0;
}

const struct a10_scenario *pe32_theater_tally(struct a10_tally *tally)
{
    *tally = counted;
    return active;
}

#else

const struct a10_scenario *pe32_theater_tally(struct a10_tally *tally)
{
    *tally = (struct a10_tally){.taxiing = 0};
    return 0;
}

int pe32_theater_install(pe32_u8 *image, pe32_u32 size)
{
    (void)image;
    (void)size;
    return -1;
}

#endif
