/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

/* Units and flight paths of a mission database, editable and written back
   as a database the game can load. See docs/tactical-map.md. */
#ifndef A10_MISSION_PLAN_H
#define A10_MISSION_PLAN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    PLAN_MAX_WAYPOINTS = 48,
    PLAN_EDIT_WAYPOINTS = 20, /* The Mac game's limit for added waypoints. */
    PLAN_MAX_TOKENS = 12,
    PLAN_MAX_ARGS = 4,
};

typedef struct {
    uint16_t symbol;
    int nargs;
    int32_t args[PLAN_MAX_ARGS];
} PlanToken;

typedef struct {
    double x, y, z;
    bool labelled; /* The script names this vertex, perhaps without commands. */
    PlanToken label;
    PlanToken tokens[PLAN_MAX_TOKENS];
    int ntokens;
} PlanWaypoint;

typedef struct {
    uint16_t symbol;
    uint32_t leaf;  /* 0 for a path created here. */
    uint32_t entry; /* Placement below ORDNANCE, 0 for a new path. */
    uint32_t style; /* Leaf that supplies the fields we do not edit. */
    PlanWaypoint points[PLAN_MAX_WAYPOINTS];
    int npoints;
    bool dirty;
} PlanPath;

typedef struct {
    uint32_t node;
    const char *name;
    const char *brain; /* Token after chit: a10, mig29, sam ... */
    double x, y, z;
    int side; /* 1 US, 3 Soviet/Cuban, 0 when not given. */
    bool pilot;
    bool discovered;
    int path; /* Index into paths, or -1. */
    bool locked; /* Has a path this module cannot edit. */
    bool path_changed;
} PlanUnit;

typedef struct {
    const char *name;
    PlanUnit *units;
    int nunits;
} PlanMission;

typedef struct {
    unsigned char *data;
    size_t size;
    char *symbols; /* Grows when names are added. */
    size_t nsymbols;
    uint32_t ordnance;
    PlanPath **paths;
    int npaths;
    PlanMission *missions; /* File order, by which the game picks them. */
    int nmissions;
    bool modified;
} Plan;

int plan_open(Plan *plan, const char *path);
int plan_open_memory(Plan *plan, const void *bytes, size_t size);
void plan_close(Plan *plan);

/* Editable path of a unit. A path shared with other units is copied first.
   Returns NULL if the unit has none. */
PlanPath *plan_edit_path(Plan *plan, int mission, int unit);
/* Give a unit without a path one that starts at (x, z). */
PlanPath *plan_new_path(Plan *plan, int mission, int unit, double x, double z);
/* Other units that fly the same path. */
int plan_path_users(const Plan *plan, int path);

/* Insert before index, or append when index equals npoints. */
int plan_insert(Plan *plan, PlanPath *path, int index, double x, double z);
int plan_delete(Plan *plan, PlanPath *path, int index);
void plan_move(Plan *plan, PlanPath *path, int index, double x, double z);

/* Commands such as alt, vel, targets, TFR, takeOff and land. */
bool plan_get(const Plan *plan, const PlanWaypoint *point, const char *command,
              int32_t *value);
/* nargs is 0 or 1. Replaces an existing command of that name. */
int plan_set(Plan *plan, PlanPath *path, int index, const char *command, int nargs,
             int32_t value);
void plan_clear(Plan *plan, PlanPath *path, int index, const char *command);

/* Serialize to a new malloc'd buffer. */
unsigned char *plan_write(Plan *plan, size_t *size);
/* Write through a temporary file next to the target. */
int plan_save(Plan *plan, const char *path);

#endif
