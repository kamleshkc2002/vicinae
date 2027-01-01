#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")"
if [[ ${1:-} != inner ]]; then
  for rev in before after; do
    PATH=/usr/bin:/bin /bin/bash private-cosmic.sh /bin/bash "$PWD/panel.sh" inner "$rev"
  done
  exit
fi
rev=$2
s=${XDG_RUNTIME_DIR%/cosmic-rt}
[[ $s == "$PWD"/private-session.* && $DBUS_SESSION_BUS_ADDRESS == "unix:path=$s/bus.sock" ]] || exit 2
mkdir -p "$XDG_CONFIG_HOME/cosmic/com.system76.CosmicPanel/v1" "$XDG_CONFIG_HOME/cosmic/com.system76.CosmicPanel.Panel/v1"
if [[ ! -e "$HOME/.config" ]]; then ln -s "$XDG_CONFIG_HOME" "$HOME/.config"; fi
echo '["Panel"]' > "$XDG_CONFIG_HOME/cosmic/com.system76.CosmicPanel/v1/entries"
conf=$XDG_CONFIG_HOME/cosmic/com.system76.CosmicPanel.Panel/v1
cp /usr/share/cosmic/com.system76.CosmicPanel.Panel/v1/* "$conf/"
echo 'Some(([], ["com.system76.CosmicAppletStatusArea"]))' > "$conf/plugins_wings"
echo 'None' > "$conf/plugins_center"
echo 'All' > "$conf/output"
echo 'Never' > "$conf/autohide"
echo '1.0' > "$conf/opacity"
echo 'M' > "$conf/size"
export PRIVATE_TRAY_TEST=1
QT_QPA_PLATFORM=offscreen "$PWD/build/$rev" stay >"$rev-host.log" 2>&1 &
probe=$!
sleep 3.65
busctl --user --no-pager list | grep -E 'Notifier|CosmicApplet' || true
cosmic-applet-status-area --status-notifier-watcher >"$rev-watcher.log" 2>&1 &
watcher=$!
sleep .15
cosmic-panel >"$rev-panel.log" 2>&1 &
panel=$!
sleep 7
busctl --user --no-pager list | grep -E 'Notifier|CosmicApplet' || true
busctl --user get-property org.kde.StatusNotifierWatcher /StatusNotifierWatcher org.kde.StatusNotifierWatcher RegisteredStatusNotifierItems
XDG_RUNTIME_DIR="$s/sway-rt" WAYLAND_DISPLAY=wayland-1 grim "$rev-panel.png"
kill "$panel" "$watcher" "$probe" || true
wait || true
