/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com> */
/* SPDX-License-Identifier: GPL-3.0-or-later */

/* Scales and lettering of the instrument panel, drawn by ourselves: the old
 * ones go away from the game's picture, ours are in a finer one that only has
 * the ink. Places are pixels of the largest art, angles are 0 for up and turn
 * to the right. */

#include "cockpit_ink.h"

#include <SDL3/SDL.h>
#include <math.h>
#include <stdlib.h>

enum { FINE = 4 };              /* pixels of the ink for one of the largest art */

typedef struct { unsigned char *data; } Ink;

/* ---- The dials ------------------------------------------------------------- */

/* A face gets the colour that most of it has, except in the box. */
static const struct face { float x, y, r, keep[4]; } FACES[] = {
    {319.4f, 84.5f, 48, {0}}, {377.5f, 587.5f, 86, {0}}, {393.5f, 771.5f, 76, {0}}, {229, 781.5f, 70, {0}}, {76.5f, 779, 69, {0}},
    {803.5f, 587.5f, 83, {0}}, {798, 774.5f, 83, {760, 796, 834, 816}}, {590, 970.5f, 85, {0}},
    {1043, 1091, 82, {1006, 1107, 1080, 1129}},
    {778, 932, 52, {0}}, {883, 932, 52, {0}}, {991.5f, 932, 52, {0}}, {1096.5f, 932, 52, {0}},
    {778, 1037, 52, {0}}, {883, 1037, 52, {0}}, {778, 1141.5f, 52, {0}}, {883, 1141.5f, 52, {0}},
};
/* The scale of the flaps is lighter: middle, radius from and to. */
static const float FLAPS[4] = {73.5f, 780.5f, 36, 70};

/* COUNT lines from FIRST on, every EACHth is longer. */
static const struct { float x, y, first, step; int count, each; float out, in, longer, half, half_longer; } SCALES[] = {
    {796.5f, 775, 0, 7.2f, 50, 5, 80.5f, 73.5f, 68, 0.7f, 1.2f},                /* height */
    {393.5f, 772, 30, 6, 51, 10, 74.5f, 67, 64, 0.7f, 1.2f}, {393.5f, 772, 0, 0, 1, 1, 74.5f, 0, 64, 0, 1.2f},
    {228.7f, 781.3f, 0, 6, 60, 5, 67, 62.5f, 58, 0.6f, 1.1f},                   /* clock */
    {589.8f, 970.6f, 0, 10, 36, 3, 83, 75, 69, 0.8f, 1.3f},                     /* compass */
    {1042.5f, 1091.5f, 12.5f, 2.583f, 61, 10, 78, 71, 62, 0.55f, 1.2f},         /* fuel */
    {1042.5f, 1091.5f, 192.5f, 2.583f, 61, 10, 78, 71, 62, 0.55f, 1.2f},
    {1042.5f, 1091.5f, 25.4f, 25.83f, 6, 1, 78, 0, 67, 0, 0.8f},
    {1042.5f, 1091.5f, 205.4f, 25.83f, 6, 1, 78, 0, 67, 0, 0.8f},
    {803.5f, 587.5f, 270, 4.72f, 6, 5, 81, 71.5f, 66, 0.7f, 1.3f},              /* climb */
    {803.5f, 587.5f, 299.2f, 5.35f, 4, 9, 81, 71.5f, 71.5f, 0.7f, 0.7f},
    {803.5f, 587.5f, 246.4f, 4.72f, 5, 5, 81, 71.5f, 66, 0.7f, 1.3f},
    {803.5f, 587.5f, 224.7f, 5.35f, 4, 9, 81, 71.5f, 71.5f, 0.7f, 0.7f},
    {778.4f, 931.6f, 115.4f, 14, 23, 2, 48.5f, 44, 39, 0.6f, 1},                /* temperature */
    {883, 931.6f, 115.4f, 14, 23, 2, 48.5f, 44, 39, 0.6f, 1},
    {992.1f, 931.7f, 134.6f, 6.318f, 51, 5, 48.5f, 44, 39, 0.5f, 1},            /* fuel flow */
    {1096.6f, 931.7f, 134.6f, 6.318f, 51, 5, 48.5f, 44, 39, 0.5f, 1},
    {778.2f, 1036.1f, 0.3f, 6.292f, 53, 5, 48.5f, 44, 39, 0.5f, 1},             /* turns */
    {882.8f, 1036.1f, 0.3f, 6.292f, 53, 5, 48.5f, 44, 39, 0.5f, 1},
    {778.5f, 1141.2f, 90, 4.796f, 61, 5, 48.5f, 44, 39, 0.5f, 1},               /* APU */
    {882.5f, 1141.2f, 90, 5.788f, 51, 5, 48.5f, 44, 39, 0.5f, 1},
    {319.4f, 84.5f, 150, 15, 17, 2, 46.5f, 43, 39.5f, 0.5f, 1.3f},                      /* g */
    {73.5f, 780.5f, 91.5f, 2.9f, 31, 10, 67, 62.5f, 58, 0.5f, 1},               /* flaps */
};
/* Lines that have no even step: around the climb. */
static const float CLIMB[][2] = {
    {320.3f, 2}, {337.7f, 1}, {354.9f, 2}, {8.3f, 1}, {20.5f, 2}, {30.5f, 1}, {40.4f, 2}, {50.5f, 1}, {60.4f, 2}, {69.3f, 1}, {79, 2},
    {219.7f, 2}, {202.3f, 1}, {185.1f, 2}, {171.7f, 1}, {159.5f, 2}, {149.5f, 1}, {139.6f, 2}, {129.5f, 1}, {119.6f, 2}, {110.7f, 1}, {101, 2},
};
/* The radar screen, and radius and half of the width of its rings. */
static const float SCOPE[2] = {377.5f, 587.5f}, SCOPE_RINGS[][2] = {{18, 0.45f}, {36, 0.45f}, {54.4f, 0.9f}};
/* Middle, angle of the first, step, radius, height, half of a stroke. */
static const struct { float x, y, first, step, r, high, half; const char *text[13]; } NUMBERS[] = {
    {796.5f, 775, 0, 36, 60, 11.5f, 0.95f, {"0", "1", "2", "3", "4", "5", "6", "7", "8", "9"}},
    {393.5f, 772, 0, 60, 55.5f, 12, 1, {"0", "1", "2", "3", "4", "5"}},
    {228.7f, 781.3f, 30, 30, 50, 9, 0.8f, {"1", "2", "3", "4", "5", "6", "7", "8", "9", "10", "11", "12"}},
    {589.8f, 970.6f, 0, 90, 57, 16, 1.4f, {"N", "E", "S", "W"}},
    {589.8f, 970.6f, 30, 90, 59, 10.5f, 0.9f, {"3", "12", "21", "30"}},
    {589.8f, 970.6f, 60, 90, 59, 10.5f, 0.9f, {"6", "15", "24", "33"}},
    {1042.5f, 1091.5f, 12.5f, 25.83f, 56, 11, 0.95f, {"", "5", "4", "3", "2", "1"}},
    {1042.5f, 1091.5f, 192.5f, 25.83f, 56, 11, 0.95f, {"", "1", "2", "3", "4", "5"}},
    {1042.5f, 1091.5f, 0, 180, 58, 12, 1, {"6", "0"}},
    {803.5f, 587.5f, 270, 0, 60, 12, 1, {"0"}}, {803.5f, 587.5f, 90, 0, 62, 12, 1, {"6"}},
    {803.5f, 587.5f, 320.3f, 34.6f, 59, 11.5f, 0.95f, {"1", "2"}}, {803.5f, 587.5f, 185.1f, 34.6f, 59, 11.5f, 0.95f, {"2", "1"}},
    {803.5f, 587.5f, 41, 98, 58, 11.5f, 0.95f, {"4", "4"}},
    {778.4f, 931.6f, 115.4f, 28, 33, 7, 0.62f, {"1", "2", "3", "4", "5", "6", "7", "8", "9", "10", "11", "12"}},
    {883, 931.6f, 115.4f, 28, 33, 7, 0.62f, {"1", "2", "3", "4", "5", "6", "7", "8", "9", "10", "11", "12"}},
    {992.1f, 931.7f, 134.6f, 31.59f, 33, 7, 0.62f, {"0", "5", "10", "15", "20", "25", "30", "35", "40", "45", "50"}},
    {1096.6f, 931.7f, 134.6f, 31.59f, 33, 7, 0.62f, {"0", "5", "10", "15", "20", "25", "30", "35", "40", "45", "50"}},
    {778.2f, 1036.1f, 0.3f, 31.46f, 33, 7, 0.62f, {"0", "10", "20", "30", "40", "50", "60", "70", "80", "90", "100"}},
    {882.8f, 1036.1f, 0.3f, 31.46f, 33, 7, 0.62f, {"0", "10", "20", "30", "40", "50", "60", "70", "80", "90", "100"}},
    {778.5f, 1141.2f, 90, 47.96f, 33, 7, 0.62f, {"0", "20", "40", "60", "80", "100", "120"}},
    {882.5f, 1141.2f, 90, 28.94f, 33, 7, 0.62f, {"0", "1", "2", "3", "4", "5", "6", "7", "8", "9", "10"}},
    {319.4f, 84.5f, 150, 30, 32, 9.5f, 0.85f, {"-3", "-2", "-1", "0", "1", "2", "3", "4", "5"}},
};

/* ---- Lettering ------------------------------------------------------------- */

/* WIPE: half of the width of the old text, 0 on a face. DOWN: from one letter
 * to the next one below. */
static const struct { float x, y, high, half, wipe, down; const char *text; } WORDS[] = {
    {99, 748.5f, 10.5f, 1, 0, 0, "FLAPS"}, {99, 760, 6, 0.6f, 0, 0, "DEGREES"}, {42, 812, 9.5f, 0.95f, 0, 0, "GEAR"},
    {43, 732.5f, 8.5f, 0.7f, 0, 0, "N"}, {26, 757, 8.5f, 0.7f, 0, 0, "L"}, {60, 757, 8.5f, 0.7f, 0, 0, "R"},
    {122.5f, 785.5f, 9, 0.8f, 0, 0, "0"}, {116.5f, 801.5f, 9, 0.8f, 0, 0, "10"},
    {101, 819, 9, 0.8f, 0, 0, "20"}, {83.5f, 829.5f, 9, 0.8f, 0, 0, "30"},
    {393.5f, 791.5f, 14, 1.35f, 0, 0, "CAI"}, {393.5f, 806.5f, 7.5f, 0.7f, 0, 0, "100xKNOTS"},
    {804.5f, 549, 11, 1, 0, 0, "CLIMB"}, {804, 561.5f, 5.5f, 0.5f, 0, 0, "1000FT PER MIN"},
    {747.5f, 560, 6.5f, 0.6f, 0, 0, ".5"}, {750.5f, 569, 6.5f, 0.6f, 0, 0, "UP"},
    {758, 606, 6.5f, 0.6f, 0, 0, "DOWN"}, {747.5f, 615.5f, 6.5f, 0.6f, 0, 0, ".5"},
    {820, 748, 13, 1.2f, 0, 0, "ALT"},
    {779, 911.5f, 5.5f, 0.5f, 0, 0, "TEMP"}, {778.5f, 920, 5.5f, 0.5f, 0, 0, "*C x 100"},
    {883.5f, 911.5f, 5.5f, 0.5f, 0, 0, "TEMP"}, {883, 920, 5.5f, 0.5f, 0, 0, "*C x 100"},
    {992, 920, 6.5f, 0.6f, 0, 0, "FUEL"}, {992, 942.5f, 6.5f, 0.6f, 0, 0, "FLOW"},
    {1096.6f, 920, 6.5f, 0.6f, 0, 0, "FUEL"}, {1096.6f, 942.5f, 6.5f, 0.6f, 0, 0, "FLOW"},
    {778.5f, 1047.5f, 5.3f, 0.5f, 0, 0, "PERCENT"}, {778.5f, 1056, 5.3f, 0.5f, 0, 0, "RPM"},
    {883, 1047.5f, 5.3f, 0.5f, 0, 0, "PERCENT"}, {883, 1056, 5.3f, 0.5f, 0, 0, "RPM"},
    {796, 1126, 8, 0.8f, 0, 0, "APU"}, {779, 1155, 6, 0.55f, 0, 0, "%RPM"},
    {881, 1123.5f, 7.5f, 0.75f, 0, 0, "APU"}, {907, 1129, 7, 0.65f, 0, 0, "EGT"}, {883, 1154, 5.5f, 0.5f, 0, 0, "*C x 100"},
    {1043, 1061.5f, 12, 1.15f, 0, 0, "FUEL"}, {1043, 1074.5f, 6.5f, 0.6f, 0, 0, "LBS x 1000"},
    {1043, 1134.5f, 5, 0.45f, 0, 0, "TOTAL LBS"}, {319.4f, 67, 9, 0.8f, 0, 0, "G"},
    /* HUD. */
    {197.5f, 519.5f, 9.5f, 0.9f, 39, 0, "HUD MODE"}, {200, 534.8f, 7.5f, 0.6f, 11, 0, "OFF"},
    {231, 544.8f, 7.5f, 0.6f, 13, 0, "NAV"}, {252.3f, 578.7f, 7.5f, 0.6f, 14.5f, 0, "PAVE"},
    {231, 612.6f, 7.5f, 0.6f, 13.5f, 0, "CCIP"}, {138, 635.7f, 9.5f, 0.9f, 49, 0, "HUD OPTIONS"},
    {592.3f, 502, 7.5f, 0.65f, 15, 0, "RWR"}, {592, 555.8f, 7.5f, 0.65f, 13, 0, "MFD"},
    /* Weapons. */
    {72.5f, 887.7f, 8.5f, 0.7f, 25, 0, "MASTER"}, {72.5f, 899.7f, 7, 0.6f, 12, 0, "ARM"}, {72.5f, 955.8f, 7, 0.6f, 13, 0, "SAFE"},
    {237.5f, 875.6f, 7, 0.6f, 50, 0, "WEAPONS STATIONS"}, {369, 896.7f, 8.5f, 0.7f, 30, 0, "RDS REM"},
    {369.3f, 955.8f, 7, 0.6f, 15, 0, "RESET"}, {442, 900.7f, 8.5f, 0.7f, 32, 0, "GUN RATE"},
    {443, 912.8f, 7, 0.6f, 7, 0, "HI"}, {443.3f, 963.7f, 7, 0.6f, 8, 0, "LO"},
    {50.5f, 1137.7f, 7, 0.6f, 22, 0, "RIP QTY"}, {131, 1107.7f, 8.5f, 0.7f, 41, 0, "ELECT FUZING"},
    {129, 1121.8f, 7, 0.6f, 12, 0, "INST"}, {102.5f, 1129.8f, 7, 0.6f, 8, 0, "VT"}, {94.5f, 1142.3f, 7, 0.6f, 4, 8.1f, "SAFE"},
    {152.5f, 1131.6f, 7, 0.6f, 4, 0, "1"}, {160.5f, 1155, 7, 0.6f, 4.5f, 0, "2"}, {164.7f, 1141.8f, 7, 0.6f, 10, 0, "DLY"},
    {245.5f, 1097.7f, 8.5f, 0.7f, 44, 0, "RELEASE MODE"}, {244, 1111.8f, 7, 0.6f, 13, 0, "JETT"},
    {212.5f, 1122.8f, 7, 0.6f, 11, 0, "PRS"}, {281.7f, 1114.7f, 7, 0.6f, 9, 0, "RIP"}, {281.7f, 1123.8f, 7, 0.6f, 11, 0, "PRS"},
    {197.8f, 1154.7f, 7, 0.6f, 10, 0, "SGL"}, {291.7f, 1150.8f, 7, 0.6f, 9, 0, "RIP"}, {291.7f, 1159.8f, 7, 0.6f, 10, 0, "SGL"},
    {358, 1107.7f, 8.5f, 0.7f, 40, 0, "MECH FUZING"}, {363, 1121.8f, 7, 0.6f, 11, 0, "N/T"},
    {339, 1129.8f, 7, 0.6f, 12, 0, "TAIL"}, {328.5f, 1142.3f, 7, 0.6f, 4, 8.1f, "SAFE"}, {339.5f, 1180.7f, 7, 0.6f, 13.5f, 0, "NOSE"},
    {439.5f, 1137.8f, 7, 0.6f, 26, 0, "RIP INTVL"}, {438.5f, 1145.9f, 5, 0.45f, 19, 0, "MSEC x 10"},
    /* Between them. */
    {513.6f, 1090.4f, 8, 0.65f, 5, 10.1f, "ENGN"}, {589, 1090.4f, 8, 0.65f, 5, 10.1f, "STRT"},
    {622.5f, 1095.5f, 6.8f, 0.6f, 4, 8, "CLS"}, {675.5f, 1095.5f, 6.8f, 0.6f, 4, 8, "OPN"},
    {649.5f, 1123.8f, 8.5f, 0.7f, 32, 0, "FUEL DOOR"}, {519.5f, 1174.8f, 7.2f, 0.62f, 28, 0, "CHAFF REM"},
    {660, 1174.8f, 7.2f, 0.62f, 28, 0, "FLARE REM"}, {590.5f, 1189.8f, 7.2f, 0.62f, 21, 0, "REL QTY"},
    /* The striped plates. */
    {205, 424, 7, 0.6f, 12, 0, "EXT"}, {205, 434, 7, 0.6f, 19, 0, "STORES"}, {205, 443.7f, 7, 0.6f, 12.5f, 0, "JETT"},
    {943.5f, 427, 7, 0.6f, 12.5f, 0, "FIRE"}, {943.5f, 436.8f, 7, 0.6f, 16, 0, "EXTNG"}, {943.5f, 446.3f, 7, 0.6f, 16, 0, "DISCH"},
};
/* Half of the width, then places up to a 0. */
static const float LINES[][18] = {
    {0.5f, 198.5f, 541, 198.5f, 548}, {0.5f, 226, 551.5f, 221.5f, 556}, {0.5f, 230.5f, 578.7f, 237, 578.7f},
    {0.5f, 221.5f, 601.5f, 226, 605.7f},
    {0.55f, 17.5f, 645.5f, 27.3f, 635.7f, 87.7f, 635.7f}, {0.55f, 188.5f, 635.7f, 250.5f, 635.7f, 259.5f, 644.5f},
    {0.55f, 511.5f, 506, 511.5f, 501.8f, 577.5f, 501.8f}, {0.55f, 607.5f, 501.8f, 673.5f, 501.8f, 673.5f, 506},
    {0.55f, 511.5f, 559.5f, 511.5f, 555.5f, 577.5f, 555.5f}, {0.55f, 607.5f, 555.5f, 673.5f, 555.5f, 673.5f, 559.5f},
    {1.3f, 182, 874, 160.5f, 874, 145, 889.5f, 145, 937.5f, 104, 978.5f, 25.5f, 978.5f, 18, 986},
    {1.3f, 292.5f, 874, 315, 874, 330.5f, 889.5f, 330.5f, 937.5f, 371.5f, 978.5f, 450, 978.5f, 457.5f, 986},
    {0.5f, 128.5f, 1128.5f, 128.5f, 1132}, {0.5f, 109.5f, 1135, 113, 1138.5f}, {0.5f, 144, 1138.5f, 148, 1134.7f},
    {0.5f, 100.5f, 1154.5f, 106, 1154.5f}, {0.5f, 150.5f, 1154.5f, 155.5f, 1154.5f},
    {0.5f, 146.5f, 1127.5f, 151, 1124.2f, 156, 1123.6f, 161, 1125.3f, 165, 1129.5f, 166.7f, 1134.5f},
    {0.5f, 170.5f, 1149.5f, 171.8f, 1154.5f, 170.5f, 1160.5f, 166.5f, 1164.5f, 159.5f, 1165.7f},
    {0.5f, 243.5f, 1118.5f, 243.5f, 1122.5f}, {0.5f, 217.3f, 1128.5f, 221.5f, 1132.7f}, {0.5f, 266.5f, 1131.5f, 270.7f, 1127.5f},
    {0.5f, 207.3f, 1154.5f, 210, 1154.5f}, {0.5f, 275, 1154.5f, 280.7f, 1154.5f},
    {0.5f, 362.5f, 1128.5f, 362.5f, 1132}, {0.5f, 343.3f, 1135.3f, 346.7f, 1138.7f}, {0.5f, 334.5f, 1154.5f, 340.3f, 1154.5f},
    {0.5f, 343.3f, 1174.5f, 346.7f, 1170.5f}, {1, 486, 1140, 692, 1140},
};

/* ---- Ink ------------------------------------------------------------------- */

/* LEVEL: how much of what is below it covers. */
static void line(Ink *ink, float x0, float y0, float x1, float y1, float half, float level)
{
    x0 *= FINE, y0 *= FINE, x1 *= FINE, y1 *= FINE, half *= FINE;
    int left = SDL_max((int)(fminf(x0, x1) - half - 1), 0), right = SDL_min((int)(fmaxf(x0, x1) + half + 1), COCKPIT_INK_WIDTH - 1);
    int up = SDL_max((int)(fminf(y0, y1) - half - 1), 0), down = SDL_min((int)(fmaxf(y0, y1) + half + 1), COCKPIT_INK_HEIGHT - 1);
    const float dx = x1 - x0, dy = y1 - y0, far = fmaxf(dx * dx + dy * dy, 1e-6f);
    for (int y = up; y <= down; ++y) for (int x = left; x <= right; ++x) {
        float px = (float)x + 0.5f - x0, py = (float)y + 0.5f - y0;
        float t = SDL_clamp((px * dx + py * dy) / far, 0.0f, 1.0f);
        float over = half + 0.5f - hypotf(px - t * dx, py - t * dy);
        if (over <= 0) continue;
        unsigned char value = (unsigned char)(fminf(over, 1) * level * 255 + 0.5f);
        unsigned char *at = &ink->data[y * COCKPIT_INK_WIDTH + x];
        if (value > *at) *at = value;
    }
}

static void ring_line(Ink *ink, float x, float y, float r, float from, float till, float half, float level)
{
    int steps = (int)(fabsf(till - from) / 3) + 1;
    for (int i = 0; i < steps; ++i) {
        float a = (from + (till - from) * (float)i / (float)steps) * SDL_PI_F / 180;
        float b = (from + (till - from) * (float)(i + 1) / (float)steps) * SDL_PI_F / 180;
        line(ink, x + r * sinf(a), y - r * cosf(a), x + r * sinf(b), y - r * cosf(b), half, level);
    }
}

/* A stroke from one place to the next. Slight turns get round, right angles
 * stay. Strokes that end where they began have no ends. */
static void stroke(Ink *ink, const float (*at)[2], int count, float half, float level)
{
    enum { STEPS = 6 };
    bool closed = count > 3 && at[0][0] == at[count - 1][0] && at[0][1] == at[count - 1][1];
    float x = at[0][0], y = at[0][1];
    if (closed) x = (at[0][0] + at[1][0]) / 2, y = (at[0][1] + at[1][1]) / 2;
    for (int i = 1; i < count + (closed ? 1 : 0); ++i) {
        const float *here = at[i < count ? i : 1], *before = at[i < count ? i - 1 : 0];
        const float *next = i + 1 < count ? at[i + 1] : closed && i < count ? at[1] : NULL;
        if (closed && i == count) break;
        if (!next) {
            line(ink, x, y, here[0], here[1], half, level);
            break;
        }
        float ax = here[0] - before[0], ay = here[1] - before[1], bx = next[0] - here[0], by = next[1] - here[1];
        float to_x = here[0] + bx / 2, to_y = here[1] + by / 2;
        if (ax * bx + ay * by < 0.3f * hypotf(ax, ay) * hypotf(bx, by)) {
            line(ink, x, y, here[0], here[1], half, level);
            line(ink, here[0], here[1], to_x, to_y, half, level);
        } else {
            float from_x = x, from_y = y, last_x = x, last_y = y;
            for (int k = 1; k <= STEPS; ++k) {
                float t = (float)k / STEPS, u = 1 - t;
                float nx = u * u * from_x + 2 * u * t * here[0] + t * t * to_x;
                float ny = u * u * from_y + 2 * u * t * here[1] + t * t * to_y;
                line(ink, last_x, last_y, nx, ny, half, level);
                last_x = nx, last_y = ny;
            }
        }
        x = to_x, y = to_y;
    }
}

/* Lamps and buttons have the game's letters, some look better here. */
static const signed char *glyph_of(char c)
{
    static const signed char A[] = {-5,6, 0,-6, 5,6, 98,98, -3,2, 3,2, 99,99}, FOUR[] = {2,6, 2,-6, -4,2, 5,2, 99,99},
        SEVEN[] = {-4,-6, 4,-6, -1,6, 99,99};
    return c == 'A' ? A : c == '4' ? FOUR : c == '7' ? SEVEN : cockpit_glyph(c);
}

static void extent(const signed char *glyph, float *left, float *right)
{
    *left = 9, *right = -9;
    for (; glyph && glyph[0] != 99; glyph += 2)
        if (glyph[0] != 98) *left = fminf(*left, glyph[0]), *right = fmaxf(*right, glyph[0]);
    if (*left > *right) *left = -1.5f, *right = 1.5f;   /* a space */
}

/* The middle of capital letters is at X and Y. */
static void print(Ink *ink, const char *text, float x, float y, float high, float half, float down, float level)
{
    const float sy = (high - 2 * half) / 12, sx = sy * 0.95f, gap = high * 0.18f + 2 * half;
    float wide = -gap, left, right;
    for (const char *c = text; *c; ++c) {
        extent(glyph_of(*c), &left, &right);
        wide += (right - left) * sx + gap;
    }
    x -= wide / 2;
    for (int n = 0; text[n]; ++n) {
        const signed char *glyph = glyph_of(text[n]);
        extent(glyph, &left, &right);
        float x0 = down > 0 ? x + wide / 2 - (left + right) / 2 * sx : x - left * sx, y0 = y + down * (float)n;
        while (glyph && glyph[0] != 99) {
            float at[18][2];
            int count = 0;
            for (; glyph[0] < 98 && count < 18; glyph += 2, ++count)
                at[count][0] = x0 + sx * glyph[0], at[count][1] = y0 + sy * glyph[1];
            if (count == 1) line(ink, at[0][0], at[0][1], at[0][0], at[0][1], half * 1.2f, level);
            else if (count) stroke(ink, at, count, half, level);
            if (glyph[0] == 98) glyph += 2;
        }
        if (!(down > 0)) x += (right - left) * sx + gap;
    }
}

unsigned char *cockpit_ink_draw(void)
{
    const float SCALE = 0.9f, LABEL = 0.95f, DIM = 0.7f;
    Ink ink = {calloc(COCKPIT_INK_WIDTH, COCKPIT_INK_HEIGHT)};
    if (!ink.data) return NULL;
#define TICK(X, Y, A, IN, OUT, HALF, LEVEL) line(&ink, (X) + (IN) * sinf(A), (Y) - (IN) * cosf(A), (X) + (OUT) * sinf(A), \
                                          (Y) - (OUT) * cosf(A), HALF, LEVEL)
    for (size_t i = 0; i < SDL_arraysize(SCALES); ++i) for (int k = 0; k < SCALES[i].count; ++k) {
        float a = (SCALES[i].first + SCALES[i].step * (float)k) * SDL_PI_F / 180;
        bool longer = k % SCALES[i].each == 0;
        TICK(SCALES[i].x, SCALES[i].y, a, longer ? SCALES[i].longer : SCALES[i].in, SCALES[i].out,
             longer ? SCALES[i].half_longer : SCALES[i].half, SCALE);
    }
    for (size_t i = 0; i < SDL_arraysize(CLIMB); ++i)
        TICK(803.5f, 587.5f, CLIMB[i][0] * SDL_PI_F / 180, CLIMB[i][1] > 1 ? 66 : 71.5f, 81, CLIMB[i][1] > 1 ? 1.3f : 0.7f, SCALE);
    /* The radar screen, whose lines are not as bright. */
    for (int i = 0; i < 24; ++i)
        TICK(SCOPE[0], SCOPE[1], (float)i * SDL_PI_F / 12, i % 2 ? 79 : 71, 85, i % 6 ? 0.45f : 0.6f, DIM);
#undef TICK
    for (size_t i = 0; i < SDL_arraysize(SCOPE_RINGS); ++i)
        ring_line(&ink, SCOPE[0], SCOPE[1], SCOPE_RINGS[i][0], 0, 360, SCOPE_RINGS[i][1], DIM);
    line(&ink, SCOPE[0] - 2.5f, SCOPE[1], SCOPE[0] + 2.5f, SCOPE[1], 0.45f, DIM);
    line(&ink, SCOPE[0], SCOPE[1] - 2.5f, SCOPE[0], SCOPE[1] + 2.5f, 0.45f, DIM);
    ring_line(&ink, 803.5f, 587.5f, 75, 79, 101, 0.8f, SCALE);
    ring_line(&ink, 1042.5f, 1091.5f, 71, -12.5f, 12.5f, 0.6f, SCALE);
    ring_line(&ink, 1042.5f, 1091.5f, 71, 167.5f, 192.5f, 0.6f, SCALE);
    for (size_t i = 0; i < SDL_arraysize(NUMBERS); ++i)
        for (int k = 0; k < (int)SDL_arraysize(NUMBERS[i].text) && NUMBERS[i].text[k]; ++k) {
            const char *text = NUMBERS[i].text[k];
            float a = (NUMBERS[i].first + NUMBERS[i].step * (float)k) * SDL_PI_F / 180;
            float r = NUMBERS[i].r - NUMBERS[i].high * 0.22f * (float)(SDL_strlen(text) - (*text != 0)) * fabsf(sinf(a));
            print(&ink, text, NUMBERS[i].x + r * sinf(a), NUMBERS[i].y - r * cosf(a), NUMBERS[i].high, NUMBERS[i].half, 0, SCALE);
        }
    for (size_t i = 0; i < SDL_arraysize(WORDS); ++i)
        print(&ink, WORDS[i].text, WORDS[i].x, WORDS[i].y, WORDS[i].high, WORDS[i].half, WORDS[i].down,
              WORDS[i].wipe > 0 ? LABEL : SCALE);
    for (size_t i = 0; i < SDL_arraysize(LINES); ++i)
        for (const float *at = LINES[i] + 1; at + 3 < LINES[i] + SDL_arraysize(LINES[i]) && at[2] > 0; at += 2)
            line(&ink, at[0], at[1], at[2], at[3], LINES[i][0], LABEL);
    return ink.data;
}

/* ---- The old picture ------------------------------------------------------- */

typedef struct { uint32_t *pixels; int width, height; float art, shift; unsigned white; } Picture;

float cockpit_art_shift(int width)
{
    return width == 640 ? 4 : width == 832 ? -8 : width == 1024 ? -8.5f : 0;
}

static uint32_t darker(uint32_t rgb, float level)
{
    return 0xff000000u | (uint32_t)((float)(rgb >> 16 & 255) * level) << 16 |
           (uint32_t)((float)(rgb >> 8 & 255) * level) << 8 | (uint32_t)((float)(rgb & 255) * level);
}

/* The colour that most of a ring from R0 to R1 has. */
static uint32_t common(const Picture *p, float x, float y, float r0, float r1, float from, float till)
{
    struct { uint32_t rgb; int count; } seen[24];
    int used = 0, best = 0;
    for (int i = 0; i < 9; ++i) for (int k = 0; k < 40; ++k) {
        float r = r0 + (r1 - r0) * (float)i / 8, a = (from + (till - from) * ((float)k + 0.5f) / 40) * SDL_PI_F / 180;
        int px = (int)((x + r * sinf(a)) * p->art), py = (int)((y - r * cosf(a) + p->shift) * p->art), n = 0;
        if (px < 0 || py < 0 || px >= p->width || py >= p->height) continue;
        uint32_t rgb = p->pixels[py * p->width + px];
        while (n < used && seen[n].rgb != rgb) ++n;
        if (n == used) {
            if (used == (int)SDL_arraysize(seen)) continue;
            seen[used].rgb = rgb;
            seen[used++].count = 0;
        }
        if (++seen[n].count > seen[best].count) best = n;
    }
    return used ? seen[best].rgb : 0xff000000u;
}

static void wipe_face(const Picture *p, const struct face *f)
{
    const bool flaps = f->x == 76.5f;
    /* Not where the shadow of the edge is. */
    const uint32_t rgb = common(p, f->x, f->y, f->r * 0.2f, f->r * 0.75f, flaps ? 200 : 0, 360);
    const uint32_t light = flaps ? common(p, FLAPS[0], FLAPS[1], FLAPS[2] + 4, FLAPS[3] - 10, 95, 175) : 0;
    const float r = f->r + 1, inner = f->r * 0.8f, one = 1 / p->art;
    const float middle = f->y + p->shift;
    for (int y = SDL_max((int)((middle - r) * p->art), 0); y <= (int)((middle + r) * p->art) && y < p->height; ++y)
        for (int x = SDL_max((int)((f->x - r) * p->art), 0); x <= (int)((f->x + r) * p->art) && x < p->width; ++x) {
            float ax = ((float)x + 0.5f) * one, ay = ((float)y + 0.5f) * one - p->shift;
            float dx = ax - f->x, dy = ay - f->y, away = dx * dx + dy * dy;
            if (away > r * r || (ax > f->keep[0] && ay > f->keep[1] && ax < f->keep[2] && ay < f->keep[3])) continue;
            uint32_t *to = &p->pixels[y * p->width + x], colour = rgb;
            if (*to >> 24 != 255) continue;
            if (flaps && ax > FLAPS[0] && ay > FLAPS[1] &&
                hypotf(ax - FLAPS[0], ay - FLAPS[1]) > FLAPS[2]) colour = light;
            *to = colour;
            if (away <= inner * inner) continue;
            /* The edge throws a shadow, mostly from above. */
            away = sqrtf(away);
            float edge = fminf((away - inner) / (f->r - inner), 1);
            *to = darker(colour, 1 - edge * edge * (0.30f - 0.22f * dy / away));
        }
}

/* Yellow stripes are not white. */
#define BRIGHT(RGB) SDL_min(SDL_min((RGB) >> 16 & 255, (RGB) >> 8 & 255), (RGB) & 255)

/* What is as bright as ink gets the colour of the next plain pixel. Only what
 * is less than HALF from a line, or in a box if that is 0. */
static void wipe_ink(const Picture *p, float x0, float y0, float x1, float y1, float half)
{
    y0 += p->shift, y1 += p->shift;
    int left = SDL_max((int)((fminf(x0, x1) - half) * p->art), 1), up = SDL_max((int)((fminf(y0, y1) - half) * p->art), 0);
    int right = SDL_min((int)((fmaxf(x0, x1) + half) * p->art), p->width - 2);
    int down = SDL_min((int)((fmaxf(y0, y1) + half) * p->art), p->height - 1);
    const float dx = x1 - x0, dy = y1 - y0, far = hypotf(dx, dy);
#define IN(X, Y) (half <= 0 || far <= 0 || \
                  fabsf((((float)(X) + 0.5f) / p->art - x0) * dy - (((float)(Y) + 0.5f) / p->art - y0) * dx) < half * far)
    const unsigned limit = p->white * 13 / 20;
    for (int y = up; y <= down; ++y) for (int x = left; x <= right; ++x) {
        uint32_t *at = &p->pixels[y * p->width + x];
        if (BRIGHT(*at) <= limit || !IN(x, y)) continue;
        /* Straight lines are long in one direction. */
        static const signed char ways[4][2] = {{-1, 0}, {0, -1}, {1, 0}, {0, 1}};
        for (int n = 1; n < 12; ++n) {
            int k = 0;
            for (; k < 4; ++k) {
                int px = x + ways[k][0] * n, py = y + ways[k][1] * n;
                if (px < 0 || py < 0 || px >= p->width || py >= p->height) continue;
                uint32_t rgb = p->pixels[py * p->width + px];
                if (rgb >> 24 != 255 || BRIGHT(rgb) > limit) continue;
                *at = rgb;
                break;
            }
            if (k < 4) break;
        }
    }
#undef IN
}

void cockpit_ink_wipe(uint32_t *pixels, int width, int height)
{
    Picture p = {pixels, width, height, (float)width * FINE / COCKPIT_INK_WIDTH, cockpit_art_shift(width), 0};
    /* Labels of the smaller art are not at quite the same places. */
    const float more = width == COCKPIT_INK_WIDTH / FINE ? 0 : 7;
    for (size_t i = 0; i < SDL_arraysize(FACES); ++i) wipe_face(&p, &FACES[i]);
    for (int i = 0; i < width * height; i += 5)
        if (pixels[i] >> 24 == 255) p.white = SDL_max(p.white, BRIGHT(pixels[i]));
    for (size_t i = 0; i < SDL_arraysize(WORDS); ++i) {
        const float x = WORDS[i].x, y = WORDS[i].y, wide = WORDS[i].wipe + more, high = WORDS[i].high / 2 + 1.2f + more;
        if (WORDS[i].wipe > 0)
            wipe_ink(&p, x - wide, y - high, x + wide,
                     y + high + WORDS[i].down * (float)(SDL_strlen(WORDS[i].text) - 1), 0);
    }
    for (size_t i = 0; i < SDL_arraysize(LINES); ++i)
        for (const float *at = LINES[i] + 1; at + 3 < LINES[i] + SDL_arraysize(LINES[i]) && at[2] > 0; at += 2)
            wipe_ink(&p, at[0], at[1], at[2], at[3], LINES[i][0] + 1.8f + more * 0.7f);
}
#undef BRIGHT
