#!/usr/bin/env bash
# hyprhome: a canvas for every monitor, and your windows back after login.
#
#   ./install.sh              install, or update: run it again after a Hyprland update
#   ./install.sh --go-back    undo the last install or update
#   ./install.sh --uninstall  remove hyprhome and keep your settings
#   ./install.sh --purge      remove hyprhome, your settings and the saved session
#
#   --restore, --no-restore   turn the login restore on or leave it off, without asking
#
# It never needs sudo. Everything it changes is copied to one folder first,
# ~/.local/share/hyprhome-backups, which nothing loads from.
set -euo pipefail

here="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
config_dir="${XDG_CONFIG_HOME:-$HOME/.config}/hypr"
data_home="${XDG_DATA_HOME:-$HOME/.local/share}"
state_home="${XDG_STATE_HOME:-$HOME/.local/state}"

hyprland_lua="$config_dir/hyprland.lua"
settings="$config_dir/hyprhome.lua"
tuning="$config_dir/hyprhome-tuning.lua"
data_dir="$data_home/hyprhome"
state_dir="$state_home/hyprhome"
backups="$data_home/hyprhome-backups"
plugin="$data_dir/hyprhome.so"
begin="-- >>> hyprhome >>>"
end="-- <<< hyprhome <<<"

# Phantomat, which hyprhome comes from. The two can't run together.
old_name="spatialoverview"
old_data="$data_home/spatial-overview"
old_state="$state_home/spatial-overview"
old_begin="-- >>> spatial-overview >>>"
old_end="-- <<< spatial-overview <<<"

say() { printf '\033[1m%s\033[0m\n' "$*"; }
note() { printf '  %s\n' "$*"; }
fail() {
  printf 'hyprhome: %s\n' "$*" >&2
  exit 1
}

# ---- the running Hyprland ----

in_hyprland() { [[ -n ${HYPRLAND_INSTANCE_SIGNATURE:-} ]] && hyprctl version >/dev/null 2>&1; }
is_loaded() { in_hyprland && hyprctl plugin list 2>/dev/null | grep -q "^Plugin $1 "; }

# Hyprland reads its settings again whenever they change, which would swap the
# plugin under your open windows. Keep the running one until the next login.
hold_settings() {
  if is_loaded hyprhome || is_loaded "$old_name"; then
    hyprctl eval 'hl.config({ misc = { disable_autoreload = true } })' >/dev/null
    held=1
  fi
}
held=0

# ---- backups ----

# A backup is a folder with the files as they were (under files/), and the
# lists "changed" (put these back) and "created" (remove these).
backup=""
start_backup() {
  backup="$backups/$(date +%Y-%m-%d_%H-%M-%S)"
  while [[ -e $backup ]]; do backup+="_"; done
  mkdir -p "$backup/files"
  printf '%s\n' "$1" >"$backup/about"
  : >"$backup/changed"
  : >"$backup/created"
}

# Should anything go wrong half way.
trap 'code=$?; ((code == 0)) || [[ -z $backup ]] || printf "To undo what was changed so far: %s --go-back\n" "$0" >&2' EXIT

# Remember a path before touching it. Of a linked file, what it points to: that
# is what changes.
keep() {
  [[ ! -L $1 || ! -f $1 ]] || set -- "$(realpath -- "$1")"
  grep -qxF -- "$1" "$backup/changed" "$backup/created" && return 0
  if [[ -e $1 || -L $1 ]]; then
    mkdir -p "$backup/files$(dirname -- "$1")"
    cp -a -- "$1" "$backup/files$1"
    printf '%s\n' "$1" >>"$backup/changed"
  else
    printf '%s\n' "$1" >>"$backup/created"
  fi
}

# The same, and take it away.
retire() {
  [[ -e $1 || -L $1 ]] || return 0
  mkdir -p "$backup/files$(dirname -- "$1")"
  mv -- "$1" "$backup/files$1"
  printf '%s\n' "$1" >>"$backup/changed"
  note "moved to the backup: $1"
}

# Keep the five newest, and always the one from before hyprhome.
drop_old_backups() {
  local dir count=0
  while IFS= read -r dir; do
    grep -q '^first' "$dir/about" 2>/dev/null && continue
    count=$((count + 1))
    ((count <= 5)) || rm -rf -- "$dir"
  done < <(find "$backups" -mindepth 1 -maxdepth 1 -type d | sort -r)
}

# ---- hyprland.lua ----

# Takes the lines from $2 to $3 out of file $1, and the empty line before them.
# Written in place, so a linked hyprland.lua stays a link.
cut_block() {
  python3 - "$@" <<'PY'
import sys
path, begin, end = sys.argv[1:]
with open(path) as f:
    lines = f.read().split("\n")
if [l.strip() for l in lines].count(begin) != [l.strip() for l in lines].count(end):
    sys.exit(f"hyprhome: {path} has '{begin}' without its end; repair that first")
out, inside = [], False
for line in lines:
    if line.strip() == begin:
        inside = True
        if out and not out[-1].strip():
            out.pop()
    elif inside:
        inside = line.strip() != end
    else:
        out.append(line)
with open(path, "w") as f:
    f.write("\n".join(out))
PY
}

# Puts the hyprhome lines where Phantomat's were, or at the end.
write_block() {
  python3 - "$hyprland_lua" "$old_begin" "$old_end" "$begin" "$end" "$plugin" "$config_dir" <<'PY'
import json, sys
path, old_begin, old_end, begin, end, plugin, config_dir = sys.argv[1:]
quoted = lambda s: json.dumps(s, ensure_ascii=False)
block = [begin, "-- Written by hyprhome's install.sh, which also removes it (--uninstall).",
         f"hl.plugin.load({quoted(plugin)})",
         "-- Your settings, hyprhome.lua. With require, Hyprland uses them as soon as you save.",
         f"package.path = {quoted(config_dir + '/?.lua;')} .. package.path", 'require("hyprhome")', end]
with open(path) as f:
    lines = f.read().split("\n")
stripped = [l.strip() for l in lines]
for first, last in ((begin, end), (old_begin, old_end)):
    if stripped.count(first) == 1 == stripped.count(last) and stripped.index(first) < stripped.index(last):
        lines[stripped.index(first):stripped.index(last) + 1] = block
        break
    if first in stripped or last in stripped:
        sys.exit(f"hyprhome: the '{first}' lines in {path} are damaged; repair or remove them first")
else:
    while lines and not lines[-1].strip():
        lines.pop()
    lines += ["", *block, ""]
with open(path, "w") as f:
    f.write("\n".join(lines))
PY
}

# Lines outside of `begin`..`end` blocks that load one of the two plugins.
stray_loads() {
  awk -v b1="$begin" -v e1="$end" -v b2="$old_begin" -v e2="$old_end" '
    { line = $0; gsub(/^[ \t]+|[ \t]+$/, "", line) }
    line == b1 || line == b2 { inside = 1 }
    !inside && line !~ /^--/ && line ~ /(spatialoverview|hyprhome)\.(so|lua)/ { print FILENAME ":" FNR ": " $0 }
    line == e1 || line == e2 { inside = 0 }' "$1"
}

# ---- installing ----

check_requirements() {
  [[ -f $hyprland_lua ]] || fail "$hyprland_lua not found. hyprhome needs Hyprland 0.57 or newer, set up in Lua."
  local tool missing=()
  for tool in make pkg-config g++ gcc python3 wayland-scanner hyprctl; do
    command -v "$tool" >/dev/null || missing+=("$tool")
  done
  ((${#missing[@]} == 0)) || fail "not installed: ${missing[*]}. $packages"
  (($(g++ -dumpversion | cut -d. -f1) >= 15)) || fail "g++ 15 or newer is needed, this is $(g++ -dumpversion)."
  local pkg
  for pkg in hyprland hyprgraphics pangocairo pixman-1 libdrm libinput libudev wayland-server wayland-client wayland-protocols xkbcommon; do
    pkg-config --exists "$pkg" || missing+=("$pkg")
  done
  pkg-config --exists 'lua5.4 >= 5.4' || pkg-config --exists 'lua >= 5.4' || missing+=("lua 5.4")
  ((${#missing[@]} == 0)) || fail "development files missing for: ${missing[*]}. $packages"

  headers=$(pkg-config --modversion hyprland)
  if in_hyprland; then
    local running
    running=$(hyprctl version -j | python3 -c 'import json, sys; print(json.load(sys.stdin).get("version", ""))')
    [[ -z $running || $running == "$headers" ]] ||
      fail "Hyprland $running is running, but $headers is installed. Log out and in again, then run this once more."
  fi

  local stray
  stray=$(stray_loads "$hyprland_lua")
  [[ -z $stray ]] || fail "your hyprland.lua already loads this plugin in another way. Remove these lines, then run this again:
$stray"
  if grep -rqsE 'spatialoverview|hyprhome' "/var/cache/hyprpm/${USER:-$(id -un)}" --include=state.toml; then
    fail "the plugin is also installed with hyprpm. Remove it there first: hyprpm list, then hyprpm remove <name>."
  fi
}
packages="On Arch: sudo pacman -S --needed base-devel hyprland hyprgraphics pango lua python wayland-protocols"

build() {
  # make doesn't see that Hyprland's headers changed.
  local built_for="$here/.build/hyprland-version"
  if [[ ! -f $built_for || $(<"$built_for") != "$headers" ]]; then
    make -s -C "$here" clean
  fi
  say "Building hyprhome for Hyprland $headers (this takes a minute)"
  mkdir -p "$here/.build"
  make -s -C "$here" -j"$(nproc)" OUT=.build/hyprhome.so all restore >"$here/.build/install.log" 2>&1 || {
    tail -n 30 "$here/.build/install.log" >&2
    fail "building failed; nothing was changed. The whole log: $here/.build/install.log"
  }
  printf '%s\n' "$headers" >"$built_for"
}

# Copies a program in one step, so a running one is never half replaced.
put() {
  install -m "$1" -- "$2" "$3.next"
  [[ $1 != 755 ]] || strip --strip-debug "$3.next"
  mv -f -- "$3.next" "$3"
}

# What you set in Phantomat and differs here goes into the new settings.
carry_settings() {
  local lua
  lua=$(command -v lua5.4 || command -v lua || true)
  [[ -n $lua ]] || { note "no lua program found: your old settings are not carried over"; return 0; }
  local known
  known=$(grep -ohE '"[a-z_]+(:[a-z_]+)+"' "$here"/src/settings/*.cpp | tr -d '"'
    grep -ohE 'plugin:hyprhome:[a-z_:]+' "$here"/src/settings/*.cpp | sed 's/plugin:hyprhome://')
  "$lua" "$here/scripts/carry-settings.lua" "$1" "$2" "$settings" "$tuning" "$known" ||
    note "your old settings could not be read; they are in the backup"
}

ask_restore() {
  [[ -z $want_restore ]] || return 0
  want_restore=no
  [[ -t 0 ]] || return 0
  local answer
  read -rp "Open your windows again after every login, each in its place? [y/N] " answer
  [[ $answer != [yY]* ]] || want_restore=yes
}

install_all() {
  check_requirements
  local moving=0 fresh=1
  [[ ! -e $old_data && ! -e $config_dir/$old_name.lua ]] && ! grep -qF -- "$old_begin" "$hyprland_lua" || moving=1
  [[ ! -e $plugin ]] || fresh=0
  [[ -e $settings ]] || ask_restore
  build

  hold_settings
  if ((fresh)); then start_backup "first install"; else start_backup "update"; fi
  keep "$data_dir"
  mkdir -p "$data_dir"
  put 755 "$here/.build/hyprhome.so" "$plugin"
  put 755 "$here/.build/hyprhome-restore" "$data_dir/hyprhome-restore"
  install -m 755 -- "$here/install.sh" "$data_dir/install.sh"
  say "Installed in $data_dir"

  keep "$settings"
  if [[ -e $settings ]]; then
    note "your settings are kept: $settings"
  else
    install -m 644 -- "$here/examples/hyprhome.lua" "$settings"
    note "settings and keys: $settings"
    if ((moving)); then
      keep "$tuning"
      carry_settings "$config_dir/$old_name.lua" "$config_dir/$old_name-tuning.lua"
    fi
  fi
  if [[ $want_restore == yes ]]; then
    sed -i --follow-symlinks '/^hl\.plugin\.hyprhome\.restore({/,/^})/s/^  enabled = false,/  enabled = true,/' "$settings"
    if sed -n '/^hl\.plugin\.hyprhome\.restore({/,/^})/p' "$settings" | grep -q '^  enabled = true,'; then
      note "the login restore is on"
    else
      note "could not turn the login restore on: set enabled = true in $settings yourself"
    fi
  fi

  if ((moving)); then
    say "Taking Phantomat out"
    if [[ -f $old_state/canvas-memory.tsv && ! -e $state_dir/canvas-memory.tsv ]]; then
      mkdir -p "$state_dir"
      cp -- "$old_state/canvas-memory.tsv" "$state_dir/"
    fi
  fi
  keep "$hyprland_lua"
  write_block
  if ((moving)); then
    local path
    retire "$old_data"
    for path in "$config_dir/$old_name"* "$hyprland_lua".bak.*-spatial-overview; do
      retire "$path"
    done
  fi
  drop_old_backups
  note "what was there before: $backup"

  if ((held)); then
    say "Done. Log out and in again to use it; until then the version from before keeps running."
  elif in_hyprland; then
    hyprctl reload >/dev/null
    sleep 1
    is_loaded hyprhome || fail "Hyprland did not load the plugin; its message on the screen says why."
    local errors
    errors=$(hyprctl configerrors)
    [[ -z ${errors//[[:space:]]/} || $errors == "no errors" ]] || fail "hyprhome runs, but Hyprland reports problems in your settings:
$errors"
    say "Done, hyprhome is running. SUPER + CTRL + G opens the canvas, SUPER + CTRL + F finds a window."
  else
    say "Done. It starts with your next login."
  fi
}

# ---- taking it away again ----

go_back() {
  local last path
  last=$(find "$backups" -mindepth 1 -maxdepth 1 -type d ! -name 'undone-*' 2>/dev/null | sort | tail -n 1)
  [[ -n $last ]] || fail "there is nothing to go back to."
  hold_settings
  # What is there now is kept too, in case you change your mind.
  local undone="$backups/undone-$(basename -- "$last")"
  rm -rf -- "$undone"
  while IFS= read -r path; do
    [[ -e $path || -L $path ]] || continue
    mkdir -p "$undone$(dirname -- "$path")"
    cp -a -- "$path" "$undone$path"
  done < <(cat "$last/changed" "$last/created")
  while IFS= read -r path; do
    mkdir -p "$(dirname -- "$path")"
    if [[ -f $path && ! -L $path && -f $last/files$path && ! -L $last/files$path ]]; then
      cp -- "$last/files$path" "$path.next" && chmod --reference="$last/files$path" "$path.next" && mv -f -- "$path.next" "$path"
    else
      rm -rf -- "$path"
      cp -a -- "$last/files$path" "$path"
    fi
  done <"$last/changed"
  while IFS= read -r path; do rm -rf -- "$path"; done <"$last/created"
  rm -rf -- "$last"
  say "Went back to how it was before $(basename -- "$last" | tr _ ' ')."
  note "what was undone: $undone"
  finish_away
}

uninstall() {
  [[ -e $data_dir ]] || grep -qsF -- "$begin" "$hyprland_lua" || fail "hyprhome is not installed."
  hold_settings
  start_backup "uninstall"
  if [[ -f $hyprland_lua ]] && grep -qF -- "$begin" "$hyprland_lua"; then
    keep "$hyprland_lua"
    cut_block "$hyprland_lua" "$begin" "$end"
    note "taken out of $hyprland_lua"
  fi
  retire "$data_dir"
  if [[ $1 == purge ]]; then
    rm -rf -- "$settings" "$tuning" "$state_dir" "$backups"
    say "hyprhome, its settings, the saved session and all backups are deleted."
  else
    drop_old_backups
    say "hyprhome is removed."
    note "kept: $settings, and the backups in $backups (--purge deletes those too)"
  fi
  finish_away
}

finish_away() {
  if ((held)); then
    say "Log out and in again to finish; until then the running version stays."
  elif in_hyprland; then
    hyprctl reload >/dev/null
  fi
}

# ---- options ----

action=install
want_restore=""
for arg in "$@"; do
  case $arg in
  --go-back) action=go_back ;;
  --uninstall) action=uninstall ;;
  --purge) action=purge ;;
  --restore) want_restore=yes ;;
  --no-restore) want_restore=no ;;
  -h | --help)
    sed -n '2,13p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'
    exit 0
    ;;
  *) fail "unknown option: $arg (see --help)" ;;
  esac
done

case $action in
install)
  [[ -f $here/Makefile && -d $here/src ]] || fail "run install.sh from the hyprhome source folder to install or update."
  install_all
  ;;
go_back) go_back ;;
uninstall) uninstall keep ;;
purge) uninstall purge ;;
esac
