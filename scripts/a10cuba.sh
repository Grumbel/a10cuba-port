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
    '  --screen auto|WxH  initial window size (auto uses --scale)' \
    '  --scale N          window size 640x480 * N (default 2)' \
    '  --opengl           draw live flight polygons in OpenGL 3.3 (desktop or VR)' \
    '  --vr               follow the OpenXR eye resolution (Ctrl+R to recenter)' \
    '  --vr-mirror MODE   desktop view, cycle with Ctrl+M in flight' \
    '                     2d (default), left, right, both (default for --vr-sim)' \
    '  --vr-sim Y,P,R[,WxH]  preview yaw, pitch and roll in degrees without a headset' \
    '                     optional size per eye, default 864x864, maximum 4096x4096' \
    '  --stereo           experimental side-by-side view (default 1280x480)' \
    '  --eye-offset N     stereo with -128 to 128 camera units per eye (default 16)' \
    '  Negative offsets swap the eyes for cross-eye viewing.' \
    '  In stereo, --screen covers both eyes together.' \
    '  Resize in flight to change the 3D view. The cockpit stays centred.' \
    '  The game picks the cockpit art resolution at each mission start.' \
    '' \
    'Missions:' \
    '  --mission N        start list entry N (1-16: 4 training missions, then' \
    '                     12) and skip the mission screen' \
    '  --plan             edit the flight paths on a map first; its Fly button' \
    '                     starts the mission. The plan is kept for next time' \
    '  --plan-new         the same, but start again from the original paths' \
    '  --theater FILE     fly a theater file of the Mac game A-10 Attack!:' \
    '                     Germany (8 missions), Training (4) or Quickstart (2).' \
    '                     --mission N then counts from 1 (default). Works with' \
    '                     --plan. The mission screen still shows Cuba titles' \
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
mission=
plan=
theater=
while (($#)); do
  case $1 in
    --help|-h) usage; exit 0 ;;
    --disc|--iso|--game-dir|--theater)
      if (($# < 2)); then usage >&2; exit 2; fi
      case $1 in
        --disc) source_kind=disc; source_path=$2 ;;
        --iso) source_kind=iso; source_path=$2 ;;
        --game-dir) game_dir=$2 ;;
        --theater) theater=$2 ;;
      esac
      shift 2
      ;;
    --mission)
      if (($# < 2)); then usage >&2; exit 2; fi
      mission=$2
      shift 2
      ;;
    --plan) plan=${plan:-edit}; shift ;;
    --plan-new) plan=new; shift ;;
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

# Modified games live next to the installed one. The runner opens regular
# files only, and only for reading: hard links give each its own databases
# without copying the rest.
derive_game() {
  local target=$1
  if [[ $game_dir -ef $target ]]; then
    printf 'Use the original game directory, not %s\n' "$target" >&2
    exit 2
  fi
  rm -rf -- "$target"
  cp -al -- "$game_dir" "$target" 2>/dev/null || {
    rm -rf -- "$target"
    cp -R -- "$game_dir" "$target"
  }
  find "$target" -type d -exec chmod u+w {} +
}

if [[ -n $plan || -n $theater ]]; then
  if [[ ${XDG_DATA_HOME:-} == /* ]]; then
    work_dir=$XDG_DATA_HOME/a10cuba-native
  else
    work_dir=${HOME:?Set HOME to use --plan or --theater}/.local/share/a10cuba-native
  fi
  mkdir -p -- "$work_dir"
fi

# The mission list has four training missions before the campaign.
missions=12
suffix=
if [[ -n $theater ]]; then
  if [[ ! -f $theater ]]; then
    printf 'Theater file not found: %s\n' "$theater" >&2
    exit 1
  fi
  suffix=${theater##*/}
  suffix=${suffix,,}
  suffix=-${suffix//[^a-z0-9]/_}
  converted=$(mktemp -d "$work_dir/.theater.XXXXXXXX")
  trap 'rm -rf -- "$converted"' EXIT
  python3 -I "$ui_tools/a10mac.py" "$theater" --cuba -o "$converted" >/dev/null
  # One "germny0" style name for each mission.
  missions=$(LC_ALL=C grep -aoE '(germny|redflg|qs)[0-9]+' "$converted/CubaModels.db" |
    sort -u | wc -l)
  derive_game "$work_dir/theater$suffix"
  game_dir=$work_dir/theater$suffix
  for name in CubaModels.db CubaTerrain.db; do
    rm -f -- "$game_dir/Missions/$name"
    mv -- "$converted/$name" "$game_dir/Missions/$name"
  done
  rm -rf -- "$converted"
  trap - EXIT
  mission=${mission:-1}
  if [[ ! $mission =~ ^[0-9]+$ ]] || ((10#$mission < 1 || 10#$mission > missions)); then
    printf 'This theater has missions 1 to %d.\n' "$missions" >&2
    exit 2
  fi
  mission=$((10#$mission + 4))
fi

if [[ -n $plan ]]; then
  plan_file=$work_dir/plan$suffix.db
  source_file=$game_dir/Missions/CubaModels.db
  if [[ $plan == edit && -f $plan_file ]]; then
    source_file=$plan_file
  fi
  plan_args=()
  if [[ -n $mission ]]; then
    if [[ ! $mission =~ ^[0-9]+$ ]] || ((10#$mission < 5 || 10#$mission > 16)); then
      printf 'Only list entries 5 to 16 can be planned.\n' >&2
      exit 2
    fi
    plan_args=(--mission "$((10#$mission - 4))")
  fi
  choice=$(mktemp "$work_dir/.mission.XXXXXXXX")
  trap 'rm -f -- "$choice"' EXIT
  status=0
  "${A10_MISSION_PLANNER:-./build/a10-mission-planner}" "$source_file" -o "$plan_file" \
    --terrain "$game_dir/Missions/CubaTerrain.db" --limit "$missions" \
    --mission-file "$choice" "${plan_args[@]}" || status=$?
  if ((status != 10)); then
    exit "$status"
  fi
  mission=$(($(<"$choice") + 4))
  rm -f -- "$choice"
  trap - EXIT
  derive_game "$work_dir/planned$suffix"
  game_dir=$work_dir/planned$suffix
  rm -f -- "$game_dir/Missions/CubaModels.db"
  cp -- "$plan_file" "$game_dir/Missions/CubaModels.db"
fi
if [[ -n $mission ]]; then
  host_args=(--mission "$mission" "${host_args[@]}")
fi

host=${A10_SDL_HOST:-./build/a10-sdl-host}
exec "$host" --game-dir "$game_dir" "${ui_args[@]}" "${host_args[@]}"
