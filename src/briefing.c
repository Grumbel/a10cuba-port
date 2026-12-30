/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "briefing.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* The briefings of A-10 Cuba! are pictures of text in an 8 point Courier.
 * Within a word each character is a cell of 6x9 pixels. */
enum { CELL = 6, ROWS = 9, PITCH = 14, MAX_WIDTH = 512 };

/* Six bits for each row, from the top left. Some characters have more than one
 * form, since words begin at fractions of a pixel. */
static const struct { char c; uint64_t rows; } glyphs[] = {
    {'%', 0x29a9431a6a4000}, {'&', 0x0c408562999000},
    {'!', 0x08208208008000}, {'&', 0x062042914cc000}, {'\'', 0x08200000000000},
    {'\'', 0x08210000000000}, {'(', 0x04210410410204}, {')', 0x10204104104210},
    {'+', 0x0000823e208000}, {',', 0x0000000000010c}, {',', 0x00000000004108},
    {',', 0x00000000008210}, {'-', 0x0000003e000000}, {'.', 0x00000000008000},
    {'.', 0x0000000002a000}, {'/', 0x02084108210000}, {'0', 0x0c49249248c000},
    {'1', 0x0860820821c000}, {'2', 0x1c8a21084be000}, {'3', 0x1c88230289c000},
    {'4', 0x0431493e10e000}, {'5', 0x3e83c08289c000}, {'6', 0x0c420f2289c000},
    {'7', 0x3e882104208000}, {'8', 0x1c8a272289c000}, {'9', 0x1c8a2782118000},
    {':', 0x00008000008000}, {'A', 0x1821453e8b7000}, {'B', 0x3c4927124bc000},
    {'C', 0x0e4a082048c000}, {'D', 0x3c4924924bc000}, {'D', 0x3c4924924bc200},
    {'E', 0x3e4907104be000}, {'F', 0x3e490710438000}, {'G', 0x1c8a0be289c000},
    {'H', 0x3b4927924bb000}, {'I', 0x3e20820823e000}, {'M', 0x23daa8a28b7000},
    {'N', 0x3769a5964ba000}, {'O', 0x1c8a28a289c000}, {'P', 0x3c492710438000},
    {'R', 0x3c4927144b9000}, {'S', 0x0e49030249c000}, {'T', 0x3eaaa20821c000},
    {'U', 0x3b49249248c000}, {'V', 0x3e514508208000}, {'W', 0x3faaaa94514000},
    {'Y', 0x3651420821c000}, {'[', 0x0c20820820820c}, {']', 0x0c10410410410c},
    {'a', 0x0000c48e48f000}, {'a', 0x0001891c91e000}, {'b', 0x3041c4924bc000},
    {'b', 0x3041c4924be400}, {'c', 0x0001c8a089c000}, {'d', 0x0c11c92491e000},
    {'e', 0x0000e45f40e000}, {'e', 0x0001c8be81c000}, {'e', 0x0001c8bea1c000},
    {'e', 0x0001c8bec1c000}, {'e', 0x0001c8bec9c000}, {'e', 0x0002e45f40e000},
    {'f', 0x0621e20823e000}, {'g', 0x0001f8a289e09c}, {'h', 0x3041c4924bf000},
    {'i', 0x0803820823e000}, {'i', 0x0803820823e200}, {'j', 0x0401c104104118},
    {'k', 0x30416518536000}, {'l', 0x3820820823e000}, {'m', 0x00034aaaaaa000},
    {'n', 0x0003c4924bb000}, {'n', 0x0003c4924bb400}, {'o', 0x0001c8a289c000},
    {'g', 0x0001f8a289e08e}, {'p', 0x0003c49249c41c}, {'p', 0x0003c49249c438},
    {'p', 0x0003c49249c638}, {'q', 0x0001e92491c10e}, {'r', 0x00036610438000},
    {'s', 0x0000f40e05e000}, {'s', 0x0001e81c0bc000}, {'s', 0x0001e81c2bc000},
    {'t', 0x0821e208246000}, {'t', 0x1043c41048c000}, {'t', 0x1043c61048c000},
    {'u', 0x0003649248d000}, {'v', 0x00036514208000}, {'w', 0x0001f55528a000},
    {'w', 0x0003faaa514000}, {'x', 0x00036508536000}, {'y', 0x00036514208438},
    {'z', 0x0003e9084be000},
};

struct line {
    const unsigned char *ink;   /* a byte for each pixel */
    int width, height, top;     /* top of the capitals, can be above the picture */
};

static bool inked(const struct line *l, int x, int row)
{
    int y = l->top + row;
    return x >= 0 && x < l->width && y >= 0 && y < l->height && l->ink[y * l->width + x];
}

/* The number of pixels in a row of the picture. A long stroke is an underline. */
static int count_ink(const unsigned char *ink, int width, bool *underline)
{
    int run = 0, longest = 0, count = 0;
    for (int x = 0; x < width; ++x) {
        run = ink[x] ? run + 1 : 0;
        count += ink[x] != 0;
        if (run > longest) longest = run;
    }
    *underline = longest > 30;
    return count;
}

/* The characters from START to END, or false. OUT has room for them. */
static bool read_word(const struct line *l, int start, int end, char *out)
{
    for (int shift = 0; shift < CELL; ++shift) {
        int n = 0;
        bool known = true;
        for (int x = start - shift; known && x < end; x += CELL) {
            uint64_t rows = 0;
            int first = x;
        again:
            for (int i = 0; i < CELL * ROWS; ++i)
                rows = rows << 1 | inked(l, x + i % CELL, i / CELL);
            known = false;
            for (size_t i = 0; !known && i < sizeof glyphs / sizeof *glyphs; ++i) {
                known = glyphs[i].rows == rows;
                if (known) out[n++] = glyphs[i].c;
            }
            /* "southeastern" has a pixel or two between its halves. */
            if (!known && n && x < first + 2) {
                ++x;
                rows = 0;
                goto again;
            }
        }
        out[n] = 0;
        if (known) return true;
    }
    return false;
}

static bool read_line(const struct line *l, char *out)
{
    int blank = CELL, start = -1;
    for (int x = 0; x <= l->width + CELL; ++x) {
        bool ink = false;
        for (int row = 0; row < ROWS; ++row) ink |= inked(l, x, row);
        if (ink && start < 0) start = x;
        blank = ink ? 0 : blank + 1;
        if (start < 0 || blank < CELL) continue;
        if (!read_word(l, start, x - CELL + 1, out)) return false;
        out += strlen(out);
        *out++ = ' ';
        start = -1;
    }
    *out = 0;
    return true;
}

char *briefing_read(const unsigned char *pixels, int width, int height)
{
    if (width <= 0 || width > MAX_WIDTH || height <= 0) return NULL;
    size_t area = (size_t)width * (size_t)height;
    unsigned char *ink = malloc(area);
    char *text = malloc(area / CELL + 256), *out = text;
    char words[MAX_WIDTH];
    bool underline, below = false, ok = ink && text;
    int last = 0;
    if (ok) memcpy(ink, pixels, area);
    for (int y = 0; ok && y < height; ++y) {
        int count = count_ink(ink + y * width, width, &underline);
        /* The tail of a p can stick out below the underline. */
        if (!count || underline || (below && count <= 2)) {
            memset(ink + y * width, 0, (size_t)width);
            below = underline;
            continue;
        }
        below = false;
        /* A line without tall letters begins below the capitals, and one with a
         * stray pixel above them. */
        static const int tops[] = {0, 1, -1, -2, -3};
        struct line line = {ink, width, height, y};
        ok = false;
        for (size_t i = 0; !ok && i < sizeof tops / sizeof *tops; ++i) {
            line.top = y + tops[i];
            ok = read_line(&line, words);
        }
        size_t n = strlen(words);
        if (!ok || !n || (size_t)(out - text) + n + 4 > area / CELL + 256) {
            ok = false;
            break;
        }
        words[n - 1] = 0;
        if (out > text) {
            /* Paragraphs are further apart; headings end with a colon. */
            bool heading = out[-1] == ':';
            *out++ = heading || line.top - last > PITCH + 2 ? '\n' : ' ';
            if (!heading && out[-1] == '\n') *out++ = '\n';
        }
        memcpy(out, words, n);
        out += n - 1;
        last = line.top;
        for (y = line.top + ROWS - 1; y + 1 < height; ++y)
            if (!count_ink(ink + (y + 1) * width, width, &underline) || underline) break;
    }
    free(ink);
    if (ok && out > text) return text;
    free(text);
    return NULL;
}
