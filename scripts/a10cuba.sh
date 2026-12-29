#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Ingo Ruhnke
# SPDX-License-Identifier: GPL-3.0-or-later
# Native launcher: runs the original game in the i386 runner with an SDL host.
set -euo pipefail

usage() {
  printf '%s\n' \
    'Usage: a10cuba [OPTIONS] [-- host options]' \
    'Plays A-10 Cuba! and the missions of the Mac game A-10 Attack! natively.' \
    '' \
    'Without options it opens a window to choose a game and mission. Game files' \
    'can be added there: press "Add game file" or drop them on the window.' \
    '' \
    'Game files:' \
    '  --import FILE      add a game file, then go on. It can be the CD image of' \
    '                     A-10 Cuba! (.iso), a10_attack.sit, or a folder with' \
    '                     either game. Needed once per game' \
    '  --game-dir DIR     use DIR (with A10Cuba.exe and A10Sim.dll) directly' \
    '  Files in the current folder, its parent, ../mac, data/disc and' \
    '  ~/Downloads are found by themselves. The unpacked games are kept in the' \
    '  XDG data directory (~/.local/share by default) under a10cuba-native.' \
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
    '  --mission N        start list entry N right away (1-16: 4 training' \
    '                     missions, then 12)' \
    '  --plan             edit the flight paths on a map first; its Fly button' \
    '                     starts the mission. The plan is kept for next time' \
    '  --plan-new         the same, but start again from the original paths' \
    '  --theater NAME     fly the Mac missions of germany (1-8), redflag (1-4)' \
    '                     or quickstart (1-2); --mission N then counts from 1.' \
    '                     Works with --plan. NAME can also be a file to import' \
    '  --no-menu          skip the start window' \
    '' \
    'Other options are passed to a10-sdl-host (see a10cuba -- --help).' \
    'Controls: keyboard and mouse as in the original; gamepad layers are' \
    'documented in docs/gamepad.md (LB/RB act as shift keys).' \
    '' \
    'Examples:' \
    '  nix run .#a10cuba                              # start window' \
    '  nix run .#a10cuba -- --import a10_attack.sit   # add the Mac missions' \
    '  nix run .#a10cuba -- --theater germany --mission 3' \
    '  nix run .#a10cuba -- --screen 1920x1080 --mission 5'
}

game_dir=${A10_CUBA_DATA_DIR:-}
host_args=()
imports=()
mission=
plan=
theater=
menu=yes
while (($#)); do
  case $1 in
    --help|-h) usage; exit 0 ;;
    --import|--disc|--iso|--game-dir|--theater|--mission)
      if (($# < 2)); then
        printf '%s needs a value. See --help.\n' "$1" >&2
        exit 2
      fi
      case $1 in
        --import|--disc|--iso) imports+=("$2") ;;
        --game-dir) game_dir=$2 ;;
        --theater) theater=$2; menu= ;;
        --mission) mission=$2; menu= ;;
      esac
      shift 2
      ;;
    --plan) plan=${plan:-edit}; menu=; shift ;;
    --plan-new) plan=new; menu=; shift ;;
    --no-menu) menu=; shift ;;
    # The start window is no use in a headset.
    --vr|--vr-sim) menu=; host_args+=("$1"); shift ;;
    --)
      shift
      if [[ ${1:-} == --help || ${1:-} == -h ]]; then
        exec "${A10_SDL_HOST:-./build/a10-sdl-host}" --help
      fi
      host_args+=("$@"); break ;;
    *) host_args+=("$1"); shift ;;
  esac
done

if [[ ${XDG_DATA_HOME:-} == /* ]]; then
  data=$XDG_DATA_HOME/a10cuba-native
elif [[ ${HOME:-} == /* ]]; then
  data=$HOME/.local/share/a10cuba-native
else
  printf 'Set HOME or an absolute XDG_DATA_HOME to use this launcher.\n' >&2
  exit 1
fi
mkdir -p -- "$data"
ui_tools=${A10_UI_TOOLS:-$(dirname -- "${BASH_SOURCE[0]}")/../tools}
import_games() {
  python3 -I "$ui_tools/a10import.py" --data "$data" "$@"
}
places=("$PWD" "$PWD/data/disc" "$PWD/.." "$PWD/../mac" "${HOME:-$PWD}/Downloads")

if ((${#imports[@]})); then
  import_games -- "${imports[@]}"
fi
if [[ -e $theater ]]; then
  names=$(mktemp "$data/.names.XXXXXXXX")
  status=0
  import_games --names "$names" -- "$theater" || status=$?
  mapfile -t imported < "$names"
  rm -f -- "$names"
  if ((status)); then exit "$status"; fi
  if ((${#imported[@]} != 1)) || [[ ${imported[0]} == cuba ]]; then
    printf 'Now choose one of them, for example --theater germany.\n' >&2
    exit 2
  fi
  theater=${imported[0]}
fi

own_game_dir=$game_dir
if [[ -n $game_dir ]]; then
  menu=
else
  game_dir=$data/game
fi
if [[ -n $menu ]]; then
  choice=$(mktemp "$data/.choice.XXXXXXXX")
  trap 'rm -f -- "$choice"' EXIT
  menu_args=()
  for option in "${host_args[@]}"; do
    if [[ $option == --fullscreen ]]; then menu_args+=(--fullscreen); fi
  done
  status=0
  "${A10_START_MENU:-./build/a10-start-menu}" --data "$data" --choice "$choice" \
    --importer "$ui_tools/a10import.py" "${menu_args[@]}" -- "${places[@]}" || status=$?
  if ((status != 10)); then
    exit "$status"
  fi
  read -r theater mission action < "$choice"
  rm -f -- "$choice"
  trap - EXIT
  if [[ $theater == cuba ]]; then theater=; fi
  if [[ $action == plan ]]; then plan=edit; fi
fi

theater_dir=
if [[ -n $theater ]]; then
  case ${theater,,} in
    germany) theater=germany ;;
    redflag|red-flag|training) theater=redflag ;;
    quickstart|quick-start|qs) theater=quickstart ;;
    *)
      printf 'Unknown theater: %s. Use germany, redflag, quickstart or a file.\n' "$theater" >&2
      exit 2 ;;
  esac
  theater_dir=$data/theaters/$theater
fi
if [[ ( -z $own_game_dir && ! -f $game_dir/A10Cuba.exe ) ||
      ( -n $theater && ! -f $theater_dir/titles.txt ) ]]; then
  import_games --find -- "${places[@]}" || true
fi
if [[ ! -f "$game_dir/A10Cuba.exe" || ! -f "$game_dir/A10Sim.dll" ]]; then
  printf 'A-10 Cuba! is not set up: no A10Cuba.exe and A10Sim.dll in %s.\n' "$game_dir" >&2
  printf 'Add the CD image with: a10cuba --import "A-10 Cuba! (1996)(Activision).iso"\n' >&2
  exit 1
fi
if [[ -n $theater && ! -f $theater_dir/titles.txt ]]; then
  printf 'The Mac missions are not set up. They are in the archive of A-10 Attack!.\n' >&2
  printf 'Add it with: a10cuba --import a10_attack.sit\n' >&2
  exit 1
fi

# Native screens (mission list ...) use bitmaps extracted from the exe once.
ui_dir=${A10_CUBA_UI_DIR:-$data/ui}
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

# The mission list has four training missions before the campaign.
missions=12
suffix=
if [[ -n $theater ]]; then
  missions=$(wc -l < "$theater_dir/titles.txt")
  mission=${mission:-1}
  if [[ ! $mission =~ ^[0-9]+$ ]] || ((10#$mission < 1 || 10#$mission > missions)); then
    printf 'This theater has missions 1 to %d.\n' "$missions" >&2
    exit 2
  fi
  mission=$((10#$mission + 4))
  suffix=-$theater
  derive_game "$data/flown$suffix"
  game_dir=$data/flown$suffix
  for name in CubaModels.db CubaTerrain.db; do
    rm -f -- "$game_dir/Missions/$name"
    cp -- "$theater_dir/$name" "$game_dir/Missions/$name"
  done
  ui_args+=(--theater-dir "$theater_dir")
fi

if [[ -n $plan ]]; then
  plan_file=$data/plan$suffix.db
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
  choice=$(mktemp "$data/.mission.XXXXXXXX")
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
  derive_game "$data/planned$suffix"
  game_dir=$data/planned$suffix
  rm -f -- "$game_dir/Missions/CubaModels.db"
  cp -- "$plan_file" "$game_dir/Missions/CubaModels.db"
fi
if [[ -n $mission ]]; then
  host_args=(--mission "$mission" "${host_args[@]}")
fi

host=${A10_SDL_HOST:-./build/a10-sdl-host}
exec "$host" --game-dir "$game_dir" "${ui_args[@]}" "${host_args[@]}"
