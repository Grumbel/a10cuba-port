#!/bin/sh
# SPDX-FileCopyrightText: 2026 Ingo Ruhnke
# SPDX-License-Identifier: GPL-3.0-or-later
set -eu

script_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
repo_dir=$(dirname -- "$script_dir")
output=${1:-"$repo_dir/build/a10-pe32-native"}
mkdir -p "$(dirname -- "$output")"

# No 32-bit libc, dynamic loader, or SDL is needed for the first bootstrap.
# This is intentionally Linux/i386 only, not a 64-bit PE interpreter.
"${CC:-gcc}" -m32 -std=c11 -O2 -Wall -Wextra -Werror -ffreestanding \
    -fno-builtin -fno-stack-protector -fno-pie -fno-pic \
    -fomit-frame-pointer -mincoming-stack-boundary=2 -nostdlib -static -no-pie \
    -Wl,-e,_start -Wl,--build-id=none \
    "$repo_dir/src/pe32_start.S" "$repo_dir/src/pe32_native.c" \
    "$repo_dir/src/pe32_map.c" "$repo_dir/src/pe32_goals.c" "$repo_dir/src/pe32_replay.c" "$repo_dir/src/pe32_status.c" "$repo_dir/src/pe32_link.c" "$repo_dir/src/pe32_win32.c" \
    "$repo_dir/src/pe32_heap.c" "$repo_dir/src/pe32_io.c" "$repo_dir/src/pe32_proc.c" "$repo_dir/src/pe32_text.c" "$repo_dir/src/pe32_res.c" "$repo_dir/src/pe32_misc.c" "$repo_dir/src/pe32_winmm.c" "$repo_dir/src/pe32_sys.c" "$repo_dir/src/pe32_user.c" "$repo_dir/src/pe32_wnd.c" "$repo_dir/src/pe32_ddraw.c" "$repo_dir/src/pe32_dsound.c" "$repo_dir/src/pe32_scene.c" "$repo_dir/src/pe32_hud.c" "$repo_dir/src/pe32_panel.c" "$repo_dir/src/pe32_theater.c" "$repo_dir/src/pe32_arena.c" "$repo_dir/src/pe32_stubs.c" "$repo_dir/src/pe32_stubs.S" -o "$output"
printf 'Built %s\n' "$output"
