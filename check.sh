#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
r=$(mktemp -d)
trap 'rm -rf "$r"' EXIT
cat > "$r/bus.conf" <<'EOF'
<busconfig>
  <type>session</type>
  <listen>unix:tmpdir=/tmp</listen>
  <auth>EXTERNAL</auth>
  <policy context="default">
    <allow send_destination="*"/>
    <allow receive_sender="*"/>
    <allow own="*"/>
  </policy>
</busconfig>
EOF
run() {
  local name=$1 rev=$2 desktop=$3 mode=$4 expected=$5 rc=0
  mkdir -m700 "$r/$name"
  env -i PATH=/usr/bin:/bin LANG=C.UTF-8 HOME="$r/$name" XDG_RUNTIME_DIR="$r/$name" \
    XDG_CURRENT_DESKTOP="$desktop" QT_QPA_PLATFORM=offscreen PRIVATE_TRAY_TEST=1 \
    DBUS_SYSTEM_BUS_ADDRESS="unix:path=$r/no-system-bus" dbus-run-session --config-file="$r/bus.conf" \
    -- "$PWD/build/$rev" "$mode" >"$name.log" 2>&1 || rc=$?
  cat "$name.log"
  if ((rc != expected)); then echo "$name: expected $expected, got $rc"; return 1; fi
}
run before before COSMIC late 1 & p1=$!
run after after COSMIC late 0 & p2=$!
run early after COSMIC early 0 & p3=$!
run mixed after 'pop:CoSmIc' late 0 & p4=$!
run other after sway fallback 0 & p5=$!
rc=0
for pid in "$p1" "$p2" "$p3" "$p4" "$p5"; do wait "$pid" || rc=1; done
exit "$rc"
