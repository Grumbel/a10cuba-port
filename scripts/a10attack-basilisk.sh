#!/usr/bin/env bash
set -euo pipefail

usage() {
  cat <<'USAGE'
Usage: a10attack-basilisk [--rom FILE] [--system ZIP_OR_IMG] [--game SIT] [--prepare]

Run the Mac game A-10 Attack! in Basilisk II.
  --rom FILE    Mac ROM, needed once; a copy is kept in the data directory.
                A 512 KB Mac IIci ROM matches the default settings.
  --system FILE System 7 disk image, or a zip containing one (first run).
                It must support a color Mac; docs/mac-attack.md has the steps
  --game FILE   a10_attack.sit, version 1.5 (first run)
  --prepare     build the disks and stop
USAGE
}

rom='' system='' game='' prepare=0
while (($#)); do
  case $1 in
    --help|-h) usage; exit 0 ;;
    --prepare) prepare=1; shift ;;
    --rom|--system|--game)
      if (($# < 2)); then usage >&2; exit 2; fi
      printf -v "${1#--}" %s "$2"
      shift 2 ;;
    *) usage >&2; exit 2 ;;
  esac
done

script_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
if [[ ${XDG_STATE_HOME:-} == /* ]]; then
  state_home=$XDG_STATE_HOME
else
  state_home=${HOME:?Set HOME or XDG_STATE_HOME}/.local/state
fi
if [[ ${XDG_DATA_HOME:-} == /* ]]; then
  data_home=$XDG_DATA_HOME
else
  data_home=${HOME:?Set HOME or XDG_DATA_HOME}/.local/share
fi
state=$state_home/a10attack-basilisk
data=$data_home/a10attack-basilisk
mkdir -p -- "$state" "$data"
exec 9>"$state/.lock"
if ! flock -n 9; then
  printf 'A-10 Attack! is already running (%s).\n' "$state" >&2
  exit 1
fi

temporary=$(mktemp -d "$state/.setup.XXXXXXXX")
trap 'rm -rf -- "$temporary"' EXIT

if [[ ! -e $state/system.img ]]; then
  if [[ -z $system ]]; then
    printf 'No startup disk yet. Pass a System 7 disk image with --system FILE.\n' >&2
    exit 1
  fi
  if [[ ! -f $system ]]; then
    printf 'System 7 image not found: %s\n' "$system" >&2
    exit 1
  fi
  if [[ $system == *.zip ]]; then
    unzip -p "$system" '*.img' > "$temporary/system.img"
  else
    cp --sparse=always -- "$system" "$temporary/system.img"
  fi
  # HFS volumes have the signature "BD" at offset 1024.
  if [[ $(dd if="$temporary/system.img" bs=1 skip=1024 count=2 status=none) != BD ]]; then
    printf 'No HFS disk image in %s\n' "$system" >&2
    exit 1
  fi
  chmod u+w "$temporary/system.img"
  mv -- "$temporary/system.img" "$state/system.img"
fi

if [[ ! -e $state/game.img ]]; then
  game=${game:-$PWD/../mac/a10_attack.sit}
  if [[ ! -f $game ]]; then
    printf 'Game archive not found: %s (use --game)\n' "$game" >&2
    exit 1
  fi
  unar -q -k visible -o "$temporary/files" "$game" >/dev/null
  folder="$temporary/files/A-10 Attack!"
  if [[ ! -f "$folder/A-10 Attack! 1.5.rsrc" ]]; then
    printf 'A-10 Attack! 1.5 not found in %s\n' "$game" >&2
    exit 1
  fi
  python3 -I "${A10_MACBINARY:-$script_dir/../tools/macbinary.py}" "$folder" "$temporary/bin"
  truncate -s 40M "$temporary/game.img"
  (
    export HOME=$temporary # hfsutils keeps its current volume in $HOME
    hformat -l 'A-10 Attack' "$temporary/game.img" >/dev/null
    hmkdir ':A-10 Attack!'
    for file in "$temporary/bin/"*.bin; do
      hcopy -m "$file" ':A-10 Attack!:'
    done
    humount
  )
  mv -- "$temporary/game.img" "$state/game.img"
fi

if [[ -n $rom ]]; then
  size=$(stat -Lc %s -- "$rom")
  if ((size != 524288 && size != 1048576)); then
    printf 'Expected a 512 KB or 1 MB Mac ROM, got %s bytes: %s\n' "$size" "$rom" >&2
    exit 1
  fi
  cp -- "$rom" "$temporary/mac.rom"
  mv -f -- "$temporary/mac.rom" "$data/mac.rom"
fi
rm -rf -- "$temporary"
trap - EXIT
printf 'Disks: %s\n' "$state"
if ((prepare)); then exit 0; fi
if [[ ! -f $data/mac.rom ]]; then
  printf 'Basilisk II needs a Mac ROM. Pass one once with --rom FILE.\n' >&2
  exit 1
fi

# Keep Basilisk's preferences and parameter RAM away from ~/.config/BasiliskII.
# Basilisk shares the whole host file system unless extfs names a directory.
mkdir -p -- "$state/config/BasiliskII" "$state/shared"
if [[ ! -e $state/prefs ]]; then
  cat > "$state/prefs" <<PREFS
disk $state/system.img
disk $state/game.img
extfs $state/shared
rom $data/mac.rom
screen win/800/600
displaycolordepth 8
ramsize 33554432
modelid 5
cpu 3
fpu true
nocdrom true
nogui true
idlewait true
ignoresegv true
PREFS
fi

width=800
height=600
while read -r key mode _; do
  if [[ $key == screen && $mode =~ ^(win|dga)/([0-9]+)/([0-9]+)$ ]]; then
    if ((BASH_REMATCH[2] > 0 && BASH_REMATCH[3] > 0)); then
      width=${BASH_REMATCH[2]}
      height=${BASH_REMATCH[3]}
    fi
    break
  fi
done < "$state/prefs"

exec gamescope -w "$width" -h "$height" -W "$width" -H "$height" -S fit -- \
  env XDG_CONFIG_HOME="$state/config" BasiliskII --config "$state/prefs"
