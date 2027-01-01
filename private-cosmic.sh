#!/usr/bin/env bash
# Run a command inside a disposable, fully private nested cosmic-comp session.
#
# Isolation:
#   - private XDG_RUNTIME_DIR / HOME / XDG_*_HOME / DBUS_SESSION_BUS_ADDRESS
#   - private headless sway (no libinput devices) hosts nested cosmic-comp
#   - private WAYLAND_DISPLAY for the client, DISPLAY unset, Xwayland disabled
#   - DBUS_SYSTEM_BUS_ADDRESS points at a nonexistent socket in the private dir
#   - cleanup only terminates process groups launched by this script
#
# Special env:
#   PRIVATE_COSMIC_KEEP=1  keep the disposable session directory for inspection
#   WAYLAND_DEBUG=...      forwarded to the client command
set -u

if [ "$#" -eq 0 ]; then
  echo "usage: $0 <command> [args...]" >&2
  exit 2
fi

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd -P)
SESSION_DIR=$(mktemp -d "$SCRIPT_DIR/private-session.XXXXXX") || exit 1
chmod 700 "$SESSION_DIR"

S=$SESSION_DIR
HOME_DIR="$S/home"
SWAY_RT="$S/sway-rt"
COSMIC_RT="$S/cosmic-rt"
BUS_SOCK="$S/bus.sock"
mkdir -p "$HOME_DIR" "$S/config" "$S/data" "$S/cache" "$S/state" \
         "$SWAY_RT" "$COSMIC_RT"
chmod 700 "$HOME_DIR" "$SWAY_RT" "$COSMIC_RT"

PIDS=()
CLEANED=0

cleanup() {
  [ "$CLEANED" = 1 ] && return
  CLEANED=1
  set +m
  trap - EXIT INT TERM HUP
  local i pid round alive
  # Reverse startup order: client, cosmic-comp, sway, dbus-daemon.
  for ((i = ${#PIDS[@]} - 1; i >= 0; i--)); do
    pid=${PIDS[$i]}
    kill -TERM -- "-$pid" 2>/dev/null || true
    kill -TERM "$pid" 2>/dev/null || true
  done
  for ((round = 0; round < 30; round++)); do
    alive=0
    for pid in "${PIDS[@]}"; do
      if kill -0 -- "-$pid" 2>/dev/null || kill -0 "$pid" 2>/dev/null; then
        alive=1
        break
      fi
    done
    [ "$alive" = 0 ] && break
    sleep 0.1
  done
  for ((i = ${#PIDS[@]} - 1; i >= 0; i--)); do
    pid=${PIDS[$i]}
    kill -KILL -- "-$pid" 2>/dev/null || true
    kill -KILL "$pid" 2>/dev/null || true
  done
  wait 2>/dev/null || true
  if [ "${PRIVATE_COSMIC_KEEP:-0}" = 1 ]; then
    echo "private-cosmic: kept session directory $S" >&2
  else
    rm -rf -- "$S"
  fi
}

trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
trap 'exit 129' HUP

# Shared private environment (env -i discards host WAYLAND_DISPLAY, DISPLAY,
# DBUS_SESSION_BUS_ADDRESS, XDG_RUNTIME_DIR, etc.).
COMMON_ENV=(
  env -i
  HOME="$HOME_DIR"
  PATH="${PATH:-/usr/local/bin:/usr/bin:/bin}:/usr/bin:/bin"
  LANG="C.UTF-8"
  XDG_CONFIG_HOME="$S/config"
  XDG_DATA_HOME="$S/data"
  XDG_STATE_HOME="$S/state"
  XDG_CACHE_HOME="$S/cache"
  DBUS_SESSION_BUS_ADDRESS="unix:path=$BUS_SOCK"
  DBUS_SYSTEM_BUS_ADDRESS="unix:path=$S/system-bus-disabled.sock"
  LIBGL_ALWAYS_SOFTWARE=1
)

fail() {
  echo "private-cosmic: $*" >&2
  for f in "$S/dbus.log" "$S/sway.log" "$S/cosmic.log"; do
    [ -f "$f" ] || continue
    echo "--- $f (tail) ---" >&2
    tail -n 30 "$f" >&2 || true
  done
  exit 1
}

wait_for_socket() {
  local dir=$1 pid=$2 name=$3 timeout_steps=${4:-200}
  local i sock
  for ((i = 0; i < timeout_steps; i++)); do
    sock=$(find "$dir" -maxdepth 1 -type s -name 'wayland-*' -printf '%f\n' 2>/dev/null | head -n 1)
    if [ -n "$sock" ]; then
      printf '%s\n' "$sock"
      return 0
    fi
    kill -0 "$pid" 2>/dev/null || fail "$name exited during startup"
    sleep 0.1
  done
  fail "$name Wayland socket did not appear in $dir"
}

# set -m gives every background job its own process group (pgid == pid), so
# cleanup can terminate exactly the trees this script started.
set -m

# --- private session bus (no servicedir, no host bus) -----------------------
cat >"$S/dbus.conf" <<EOF
<!DOCTYPE busconfig PUBLIC "-//freedesktop//DTD D-Bus Bus Configuration 1.0//EN"
 "http://www.freedesktop.org/standards/dbus/1.0/busconfig.dtd">
<busconfig>
  <type>session</type>
  <listen>unix:path=$BUS_SOCK</listen>
  <auth>EXTERNAL</auth>
  <policy context="default">
    <allow send_destination="*" eavesdrop="true"/>
    <allow eavesdrop="true"/>
    <allow own="*"/>
  </policy>
</busconfig>
EOF

"${COMMON_ENV[@]}" XDG_RUNTIME_DIR="$SWAY_RT" \
  dbus-daemon --config-file="$S/dbus.conf" --nofork >"$S/dbus.log" 2>&1 &
DBUS_PID=$!
PIDS+=("$DBUS_PID")

for ((i = 0; i < 100; i++)); do
  [ -S "$BUS_SOCK" ] && break
  kill -0 "$DBUS_PID" 2>/dev/null || fail "dbus-daemon exited during startup"
  sleep 0.1
done
[ -S "$BUS_SOCK" ] || fail "private dbus socket did not appear"

# --- private headless sway hosting the nested cosmic-comp --------------------
cat >"$S/sway.conf" <<'EOF'
output HEADLESS-1 resolution 1280x800 bg #202020 solid_color
xwayland disable
default_border none
focus_follows_mouse no
EOF

"${COMMON_ENV[@]}" \
  XDG_RUNTIME_DIR="$SWAY_RT" \
  XDG_CURRENT_DESKTOP=sway \
  XDG_SESSION_TYPE=wayland \
  WLR_BACKENDS=headless \
  WLR_LIBINPUT_NO_DEVICES=1 \
  WLR_RENDERER=pixman \
  WLR_HEADLESS_OUTPUTS=1 \
  LIBGL_ALWAYS_SOFTWARE=1 \
  sway --unsupported-gpu -c "$S/sway.conf" >"$S/sway.log" 2>&1 &
SWAY_PID=$!
PIDS+=("$SWAY_PID")

SWAY_WL=$(wait_for_socket "$SWAY_RT" "$SWAY_PID" "sway") || exit 1

for ((i = 0; i < 100; i++)); do
  ls "$SWAY_RT"/sway-ipc.* >/dev/null 2>&1 && break
  kill -0 "$SWAY_PID" 2>/dev/null || fail "sway exited during startup"
  sleep 0.1
done

if [[ ${1:-} == --sway-control ]]; then
  shift
  # Supply the missing keyboard seat on a headless output without sending any keys.
  "${COMMON_ENV[@]}" XDG_RUNTIME_DIR="$SWAY_RT" WAYLAND_DISPLAY="$SWAY_WL" \
    wtype -s 20000 &
  PIDS+=("$!")
  sleep 0.2
  "${COMMON_ENV[@]}" XDG_RUNTIME_DIR="$SWAY_RT" WAYLAND_DISPLAY="$SWAY_WL" \
    XDG_CURRENT_DESKTOP=COSMIC QT_QPA_PLATFORM=wayland PRIVATE_PROBE=sway "$@" &
  CMD_PID=$!
  PIDS+=("$CMD_PID")
  wait "$CMD_PID"
  exit $?
fi
# --- nested real cosmic-comp on the private sway display ---------------------
# WAYLAND_DISPLAY is an absolute path to sway's private socket; cosmic-comp
# creates its own client-facing socket inside COSMIC_RT.
"${COMMON_ENV[@]}" \
  XDG_RUNTIME_DIR="$COSMIC_RT" \
  XDG_CURRENT_DESKTOP=COSMIC \
  XDG_SESSION_DESKTOP=COSMIC \
  XDG_SESSION_TYPE=wayland \
  WAYLAND_DISPLAY="$SWAY_RT/$SWAY_WL" \
  LIBGL_ALWAYS_SOFTWARE=1 \
  cosmic-comp --no-xwayland >"$S/cosmic.log" 2>&1 &
COSMIC_PID=$!
PIDS+=("$COSMIC_PID")

COSMIC_WL=$(wait_for_socket "$COSMIC_RT" "$COSMIC_PID" "cosmic-comp" 300) || exit 1

# --- run the requested command with the private cosmic client environment ---
CLIENT_ENV=(
  "${COMMON_ENV[@]}"
  XDG_RUNTIME_DIR="$COSMIC_RT"
  XDG_CURRENT_DESKTOP=COSMIC
  XDG_SESSION_DESKTOP=COSMIC
  XDG_SESSION_TYPE=wayland
  WAYLAND_DISPLAY="$COSMIC_WL"
  PRIVATE_PROBE=cosmic
  QT_QPA_PLATFORM=wayland
  LIBGL_ALWAYS_SOFTWARE=1
)
[ -n "${WAYLAND_DEBUG:-}" ] && CLIENT_ENV+=(WAYLAND_DEBUG="$WAYLAND_DEBUG")

"${CLIENT_ENV[@]}" "$@" &
CMD_PID=$!
PIDS+=("$CMD_PID")

wait "$CMD_PID"
CMD_STATUS=$?
exit "$CMD_STATUS"
