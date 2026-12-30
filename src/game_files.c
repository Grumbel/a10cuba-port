/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#define _GNU_SOURCE
#include "game_files.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static bool failed(const char *what, const char *path)
{
    fprintf(stderr, "Cannot %s %s: %s\n", what, path, strerror(errno));
    return false;
}

/* Into a new file next to TARGET, then over it. */
static bool copy_file(const char *source, const char *target)
{
    char part[PATH_MAX], buffer[65536];
    if (snprintf(part, sizeof part, "%s.part", target) >= (int)sizeof part) {
        errno = ENAMETOOLONG;
        return failed("write", target);
    }
    int in = open(source, O_RDONLY | O_CLOEXEC);
    if (in < 0) return failed("read", source);
    unlink(part);
    int out = open(part, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
    ssize_t n = out < 0 ? -1 : 0;
    while (out >= 0 && (n = read(in, buffer, sizeof buffer)) > 0) {
        for (ssize_t done = 0; done < n;) {
            ssize_t w = write(out, buffer + done, (size_t)(n - done));
            if (w < 0) {
                n = -1;
                break;
            }
            done += w;
        }
        if (n < 0) break;
    }
    int reason = errno;
    close(in);
    if (out >= 0 && close(out) != 0 && n == 0) {
        reason = errno;
        n = -1;
    }
    errno = reason;
    if (n < 0 || rename(part, target) != 0) {
        reason = errno;
        unlink(part);
        errno = reason;
        return failed("write", target);
    }
    return true;
}

static bool derive(const char *source, const char *target, int depth)
{
    DIR *dir = opendir(source);
    struct dirent *entry;
    bool ok = true;
    if (!dir) return failed("read", source);
    if (mkdir(target, 0755) != 0 && errno != EEXIST) {
        closedir(dir);
        return failed("create", target);
    }
    while (ok && (entry = readdir(dir))) {
        char from[PATH_MAX], to[PATH_MAX];
        struct stat a, b;
        if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) continue;
        if (snprintf(from, sizeof from, "%s/%s", source, entry->d_name) >= (int)sizeof from ||
            snprintf(to, sizeof to, "%s/%s", target, entry->d_name) >= (int)sizeof to) {
            errno = ENAMETOOLONG;
            ok = failed("copy", source);
        } else if (lstat(from, &a) != 0) {
            ok = failed("read", from);
        } else if (S_ISDIR(a.st_mode)) {
            ok = depth < 16 && derive(from, to, depth + 1);
        } else if (S_ISREG(a.st_mode)) {
            bool there = lstat(to, &b) == 0;
            if (there && a.st_dev == b.st_dev && a.st_ino == b.st_ino) continue;
            if (there && unlink(to) != 0) ok = failed("replace", to);
            else if (link(from, to) != 0) ok = copy_file(from, to);
        }
    }
    closedir(dir);
    return ok;
}

bool game_files_derive(const char *source, const char *target)
{
    struct stat a, b;
    if (stat(source, &a) != 0) return failed("read", source);
    if (stat(target, &b) == 0 && a.st_dev == b.st_dev && a.st_ino == b.st_ino) {
        fprintf(stderr, "Use the original game directory, not %s\n", target);
        return false;
    }
    return derive(source, target, 0);
}

bool game_files_replace(const char *file, const char *directory, const char *name)
{
    char target[PATH_MAX];
    if (snprintf(target, sizeof target, "%s/Missions/%s", directory, name) >= (int)sizeof target) {
        errno = ENAMETOOLONG;
        return failed("write", directory);
    }
    return copy_file(file, target);
}
