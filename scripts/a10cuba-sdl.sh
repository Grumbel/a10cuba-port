#!/bin/sh
# SPDX-FileCopyrightText: 2026 Ingo Ruhnke
# SPDX-License-Identifier: GPL-3.0-or-later
set -eu

if [ "${1:-}" = "--help" ]; then
    printf '%s\n' \
        'Usage: scripts/a10cuba-sdl.sh [a10-sdl-host options]' \
        'Builds the i386 runner and SDL host, then plays the original game from' \
        'A10_CUBA_DATA_DIR (default ./data/disc/A-10Cuba) in an SDL window.' \
        'Options: --fullscreen, --screen auto|WxH, --scale N, --mission N;' \
        'see ./build/a10-sdl-host --help.'
    exit 0
fi

./scripts/build-native-pe32.sh >/dev/null
cmake -S . -B build
cmake --build build --target a10-sdl-host
exec ./build/a10-sdl-host "$@"
