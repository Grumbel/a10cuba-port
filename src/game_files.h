/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef A10_GAME_FILES_H
#define A10_GAME_FILES_H

#include <stdbool.h>
#include <stddef.h>

/* The runner only reads the game directory. To fly other databases, make TARGET
 * a copy of SOURCE: hard links where possible, so it takes no space, and own
 * copies of the replaced databases. The originals are never written. */
bool game_files_derive(const char *source, const char *target);

/* Copy FILE over DIRECTORY/Missions/NAME. The old file is replaced, not
 * written, because it may be a link to the original. */
bool game_files_replace(const char *file, const char *directory, const char *name);

#endif
