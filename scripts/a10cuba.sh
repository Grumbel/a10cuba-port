#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Ingo Ruhnke
# SPDX-License-Identifier: GPL-3.0-or-later
# Native launcher: runs the original game in the i386 runner with an SDL host.
set -euo pipefail

usage() {
  printf '%s\n' \
    'Usage: a10cuba [--disc DIRECTORY | --iso IMAGE | --game-dir DIRECTORY]' \
    '               [OPTIONS] [-- host options]' \
    'Plays the original A-10 Cuba! natively (no Wine) in an SDL window.' \
    '' \
    'Game files:' \
    '  --iso IMAGE        copy the game from a disc image (first run only)' \
    '  --disc DIRECTORY   copy the game from an extracted disc (first run only)' \
    '  --game-dir DIR     use DIR (with A10Cuba.exe and A10Sim.dll) directly' \
    '  The files are kept in the XDG data directory (~/.local/share by' \
    '  default) under a10cuba-native/game.' \
    '  Without a source, ./data/disc is used when run from the port directory.' \
    '' \
    'Display:' \
    '  --fullscreen       fill the desktop at its aspect (16:9 etc.)' \
    '  --screen auto|WxH  window size the game is fitted to (default auto)' \
    '  --scale N          window size 640x480 * N (default 2)' \
    '  --opengl           draw live flight polygons in OpenGL 3.3 (mono)' \
    '  --vr               follow the OpenXR eye resolution (Ctrl+R to recenter)' \
    '  --vr-mirror MODE   desktop view, cycle with Ctrl+M in flight' \
    '                     2d (default), left, right, both (default for --vr-sim)' \
    '  --vr-sim Y,P,R[,WxH]  preview yaw, pitch and roll in degrees without a headset' \
    '                     optional size per eye, default 864x864, maximum 4096x4096' \
    '  --stereo           experimental side-by-side view (default 1280x480)' \
    '  --eye-offset N     stereo with -128 to 128 camera units per eye (default 16)' \
    '  Negative offsets swap the eyes for cross-eye viewing.' \
    '  In stereo, --screen covers both eyes together.' \
    '  The game renders at the tallest cockpit-art size that fits (up to' \
    '  1152x870) and is scaled up; wider than 4:3 the 3D view widens to the' \
    '  aspect with the cockpit centred (1920x1080 -> 1544x870). With auto,' \
    '  resizing the window applies when the next mission starts.' \
    '' \
    'Missions:' \
    '  --mission N        start list entry N (1-16: 4 training missions, then' \
    '                     12) and skip the mission screen' \
    '' \
    'Other options are passed to a10-sdl-host (see a10cuba -- --help).' \
    'Controls: keyboard and mouse as in the original; gamepad layers are' \
    'documented in docs/gamepad.md (LB/RB act as shift keys).' \
    '' \
    'Examples:' \
    '  nix run .#a10cuba -- --iso A10-Cuba.iso   # first run' \
    '  nix run .#a10cuba -- --fullscreen' \
    '  nix run .#a10cuba -- --screen 1920x1080 --mission 1'
}

source_kind=auto
source_path=
game_dir=${A10_CUBA_DATA_DIR:-}
host_args=()
while (($#)); do
  case $1 in
    --help|-h) usage; exit 0 ;;
    --disc|--iso|--game-dir)
      if (($# < 2)); then usage >&2; exit 2; fi
      case $1 in
        --disc) source_kind=disc; source_path=$2 ;;
        --iso) source_kind=iso; source_path=$2 ;;
        --game-dir) game_dir=$2 ;;
      esac
      shift 2
      ;;
    --)
      shift
      if [[ ${1:-} == --help || ${1:-} == -h ]]; then
        exec "${A10_SDL_HOST:-./build/a10-sdl-host}" --help
      fi
      host_args+=("$@"); break ;;
    *) host_args+=("$1"); shift ;;
  esac
done

if [[ -z $game_dir ]]; then
  if [[ ${XDG_DATA_HOME:-} == /* ]]; then
    data_home=$XDG_DATA_HOME
  elif [[ ${HOME:-} == /* ]]; then
    data_home=$HOME/.local/share
  else
    printf 'Set HOME or an absolute XDG_DATA_HOME to use this launcher.\n' >&2
    exit 1
  fi
  data="$data_home/a10cuba-native"
  game_dir="$data/game"
  if [[ ! -f "$game_dir/A10Cuba.exe" ]]; then
    if [[ $source_kind == auto ]]; then
      if [[ -f "$PWD/data/disc/A-10Cuba/A10Cuba.exe" ]]; then
        source_kind=disc
        source_path="$PWD/data/disc"
      elif [[ -f "$PWD/../A-10 Cuba! (1996)(Activision).iso" ]]; then
        source_kind=iso
        source_path="$PWD/../A-10 Cuba! (1996)(Activision).iso"
      else
        printf 'Game files not found. Pass --disc DIRECTORY or --iso IMAGE.\n' >&2
        exit 1
      fi
    fi
    mkdir -p -- "$data"
    temporary=$(mktemp -d "$data/.setup.XXXXXXXX")
    trap 'rm -rf -- "$temporary"' EXIT
    if [[ $source_kind == iso ]]; then
      if [[ ! -f $source_path ]]; then
        printf 'ISO not found: %s\n' "$source_path" >&2
        exit 1
      fi
      mkdir -p "$temporary/disc"
      7z x -y "-o$temporary/disc" -- "$source_path" 'A-10Cuba/*' CTL3D32.DLL >/dev/null
      source_path="$temporary/disc"
    fi
    for path in A-10Cuba/A10Cuba.exe A-10Cuba/A10Sim.dll A-10Cuba/Missions/CubaTerrain.db; do
      if [[ ! -f "$source_path/$path" ]]; then
        printf 'Required disc file not found: %s\n' "$source_path/$path" >&2
        exit 1
      fi
    done
    mkdir -p "$temporary/game"
    cp -R -- "$source_path/A-10Cuba/." "$temporary/game/"
    chmod -R u+w "$temporary/game"
    rm -rf -- "$game_dir"
    mv -T -- "$temporary/game" "$game_dir"
    trap - EXIT
    rm -rf -- "$temporary"
    printf 'Prepared game files in %s\n' "$game_dir"
  fi
fi
if [[ ! -f "$game_dir/A10Cuba.exe" || ! -f "$game_dir/A10Sim.dll" ]]; then
  printf 'Game directory is incomplete: %s\n' "$game_dir" >&2
  exit 1
fi

# Native screens (mission list ...) use bitmaps extracted from the exe once.
if [[ ${XDG_DATA_HOME:-} == /* ]]; then
  ui_dir=$XDG_DATA_HOME/a10cuba-native/ui
elif [[ ${HOME:-} == /* ]]; then
  ui_dir=$HOME/.local/share/a10cuba-native/ui
else
  ui_dir=
fi
ui_dir=${A10_CUBA_UI_DIR:-$ui_dir}
ui_tools=${A10_UI_TOOLS:-$(dirname -- "${BASH_SOURCE[0]}")/../tools}
ui_args=()
if [[ -n $ui_dir ]]; then
  if [[ ! -f "$ui_dir/bmp/142.bmp" ]]; then
    python3 "$ui_tools/extract_ui_assets.py" "$game_dir/A10Cuba.exe" --out "$ui_dir" >/dev/null ||
      printf 'Could not extract UI assets; using the original dialogs.\n' >&2
  fi
  if [[ -f "$ui_dir/bmp/142.bmp" ]]; then
    ui_args=(--ui-dir "$ui_dir")
  fi
fi

host=${A10_SDL_HOST:-./build/a10-sdl-host}
exec "$host" --game-dir "$game_dir" "${ui_args[@]}" "${host_args[@]}"
