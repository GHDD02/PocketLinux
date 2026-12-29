#!/usr/bin/env bash
# Reproducible rootless builder for Debian 13 (Trixie) ARM64 + Labwc + Waybar + Xwayland.
# Requires: mmdebstrap, zstd (no root required when user namespaces are enabled).
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT_DIR="${OUT_DIR:-$ROOT/build-rootfs}"
WORK="$OUT_DIR/work"
IMG="$OUT_DIR/debian13-arm64-labwc.tar.zst"
MANIFEST="$OUT_DIR/manifest.json"
MIRROR="${DEBIAN_MIRROR:-https://deb.debian.org/debian}"
SUITE="${DEBIAN_SUITE:-trixie}"

for tool in mmdebstrap zstd sha256sum; do
  command -v "$tool" >/dev/null || { echo "Missing required tool: $tool (install with apt)" >&2; exit 1; }
done

rm -rf "$WORK"
mkdir -p "$WORK" "$OUT_DIR"

PACKAGES=(
  labwc
  waybar
  fuzzel
  foot
  pcmanfm
  netsurf-gtk
  xwayland
  dbus-x11
  dbus-daemon
  dbus-bin
  libwayland-client0
  libpixman-1-0
  mesa-vulkan-drivers
  libgl1-mesa-dri
  libvulkan1
  vulkan-tools
  fonts-dejavu-core
  fonts-noto-core
  ca-certificates
  iproute2
  curl
  locales
  sudo
  nano
  less
  procps
  libasound2t64
  alsa-utils
  xkb-data
  libxkbcommon0
  adwaita-icon-theme
  wl-clipboard
  wlr-randr
)
PKG_CSV="$(IFS=,; echo "${PACKAGES[*]}")"

if [[ "$(id -u)" -eq 0 ]]; then
  MM_MODE="root"
elif unshare -Ur true 2>/dev/null; then
  MM_MODE="unshare"
else
  MM_MODE="root"
fi

echo "[rootfs] building Debian $SUITE (arm64) via mmdebstrap --mode=$MM_MODE..."
mmdebstrap \
  --mode="$MM_MODE" \
  --architectures=arm64 \
  --variant=minbase \
  --include="$PKG_CSV" \
  --customize-hook='rm -rf "$1"/var/lib/apt/lists/* "$1"/var/cache/apt/archives/*.deb "$1"/tmp/*' \
  --customize-hook='mkdir -p "$1"/usr/local/bin "$1"/etc/xdg/labwc "$1"/etc/xdg/waybar "$1"/etc/apt/apt.conf.d "$1"/run/user/0 "$1"/run/pocket "$1"/dev/shm "$1"/mnt/phone' \
  --customize-hook='cat > "$1"/usr/local/bin/pocketlinux-session <<"EOS"
#!/bin/sh
export XDG_RUNTIME_DIR="${XDG_RUNTIME_DIR:-/run/user/0}"
export WAYLAND_DISPLAY="${WAYLAND_DISPLAY:-wayland-pocket}"
export WLR_BACKENDS=wayland
export WLR_RENDERER="${WLR_RENDERER:-pixman}"
export WLR_NO_HARDWARE_CURSORS=1
export XDG_SESSION_TYPE=wayland
export MOZ_ENABLE_WAYLAND=1
export QT_QPA_PLATFORM=wayland
export GDK_BACKEND=wayland,x11
if [ "${POCKETLINUX_ZINK:-0}" = "1" ] && [ "${POCKETLINUX_GPU:-0}" = "1" ]; then
  export MESA_LOADER_DRIVER_OVERRIDE=zink
  export GALLIUM_DRIVER=zink
fi
mkdir -p "$XDG_RUNTIME_DIR"
chmod 700 "$XDG_RUNTIME_DIR"
exec dbus-run-session -- labwc
EOS
chmod 755 "$1"/usr/local/bin/pocketlinux-session' \
  --customize-hook='cat > "$1"/etc/xdg/labwc/autostart <<"EOS"
waybar >/tmp/waybar.log 2>&1 &
EOS
chmod 755 "$1"/etc/xdg/labwc/autostart' \
  --customize-hook='cat > "$1"/etc/xdg/labwc/menu.xml <<"EOS"
<?xml version="1.0" encoding="UTF-8"?>
<openbox_menu>
  <menu id="root-menu" label="PocketLinux">
    <item label="Terminal (foot)">
      <action name="Execute" command="foot"/>
    </item>
    <item label="Files (pcmanfm)">
      <action name="Execute" command="pcmanfm"/>
    </item>
    <item label="Phone Storage">
      <action name="Execute" command="pcmanfm /mnt/phone"/>
    </item>
    <item label="Launcher (fuzzel)">
      <action name="Execute" command="fuzzel"/>
    </item>
    <separator/>
    <item label="Exit">
      <action name="Exit"/>
    </item>
  </menu>
</openbox_menu>
EOS' \
  --customize-hook='cat > "$1"/etc/xdg/labwc/rc.xml <<"EOS"
<?xml version="1.0" encoding="UTF-8"?>
<labwc_config>
  <core>
    <decoration>server</decoration>
    <gap>0</gap>
  </core>
  <keyboard>
    <default/>
  </keyboard>
  <mouse>
    <default/>
  </mouse>
</labwc_config>
EOS' \
  --customize-hook='cat > "$1"/etc/xdg/waybar/config.jsonc <<"EOS"
{
  "layer": "top",
  "position": "bottom",
  "height": 34,
  "modules-left": ["custom/menu", "wlr/taskbar"],
  "modules-right": ["clock"],
  "custom/menu": {
    "format": " ☰ Apps ",
    "on-click": "fuzzel"
  },
  "wlr/taskbar": {
    "format": "{title}",
    "on-click": "activate",
    "on-click-middle": "close"
  },
  "clock": {
    "format": "{:%H:%M}"
  }
}
EOS' \
  --customize-hook='cat > "$1"/etc/xdg/waybar/style.css <<"EOS"
* {
  font-family: "DejaVu Sans", sans-serif;
  font-size: 13px;
}
window#waybar {
  background: #1b1f27;
  color: #e6edf3;
  border-top: 1px solid #30363d;
}
#custom-menu {
  background: #238636;
  color: #ffffff;
  padding: 0 10px;
  margin: 3px 4px;
  border-radius: 4px;
}
#taskbar button {
  padding: 0 8px;
  color: #c9d1d9;
}
#taskbar button.active {
  background: #30363d;
  color: #ffffff;
}
#clock {
  padding: 0 12px;
}
EOS' \
  --customize-hook='cat > "$1"/usr/local/bin/xdg-open <<"EOS"
#!/bin/sh
target="$1"
[ -n "$target" ] || exit 1
exec perl -MSocket -e '\''
  my $t = shift;
  socket(my $s, PF_UNIX, SOCK_STREAM, 0) or exit 1;
  connect($s, sockaddr_un("/run/pocket/control.sock")) or exit 1;
  print $s "open $t\n";
  close($s);
'\'' "$target"
EOS
chmod 755 "$1"/usr/local/bin/xdg-open' \
  --customize-hook='cat > "$1"/etc/apt/apt.conf.d/99pocketlinux <<"EOS"
APT::Sandbox::User "root";
Acquire::Languages "none";
EOS' \
  --customize-hook='cat > "$1"/etc/asound.conf <<"EOS"
pcm.pocket {
    type pocket
}
pcm.!default {
    type plug
    slave.pcm "pocket"
}
ctl.!default {
    type null
}
EOS' \
  --customize-hook='ALSA_SO="${PLX_ALSA_PLUGIN:-'"$ROOT"'/build-rootfs/libasound_module_pcm_pocket.so}"; if [ -f "$ALSA_SO" ]; then mkdir -p "$1/usr/lib/aarch64-linux-gnu/alsa-lib"; cp "$ALSA_SO" "$1/usr/lib/aarch64-linux-gnu/alsa-lib/libasound_module_pcm_pocket.so"; chmod 755 "$1/usr/lib/aarch64-linux-gnu/alsa-lib/libasound_module_pcm_pocket.so"; fi' \
  --customize-hook='mkdir -p "$1/usr/share/vulkan/icd.d"; cat > "$1/usr/share/vulkan/icd.d/pocket_icd.aarch64.json" <<"EOS"
{
  "file_format_version": "1.0.0",
  "ICD": {
    "library_path": "/usr/lib/aarch64-linux-gnu/libvulkan_pocket.so",
    "api_version": "1.3.0"
  }
}
EOS
chmod 644 "$1/usr/share/vulkan/icd.d/pocket_icd.aarch64.json"' \
  --customize-hook='cat > "$1/usr/local/bin/plx-zink" <<"EOS"
#!/bin/sh
export MESA_LOADER_DRIVER_OVERRIDE=zink
export GALLIUM_DRIVER=zink
export VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/pocket_icd.aarch64.json
exec "$@"
EOS
chmod 755 "$1/usr/local/bin/plx-zink"' \
  --customize-hook='VK_SO="${PLX_VK_ICD:-'"$ROOT"'/build-rootfs/libvulkan_pocket.so}"; if [ -f "$VK_SO" ]; then mkdir -p "$1/usr/lib/aarch64-linux-gnu"; cp "$VK_SO" "$1/usr/lib/aarch64-linux-gnu/libvulkan_pocket.so"; chmod 755 "$1/usr/lib/aarch64-linux-gnu/libvulkan_pocket.so"; fi' \
  "$SUITE" "$WORK/rootfs.tar" "$MIRROR"

echo "[rootfs] compressing to $IMG..."
zstd -T0 -12 -f "$WORK/rootfs.tar" -o "$IMG"
rm -f "$WORK/rootfs.tar"

SHA="$(sha256sum "$IMG" | awk '{print $1}')"
SIZE="$(stat -c%s "$IMG")"
cat > "$MANIFEST" <<EOF
{
  "name": "debian13-arm64-labwc",
  "suite": "$SUITE",
  "arch": "arm64",
  "file": "$(basename "$IMG")",
  "size": $SIZE,
  "sha256": "$SHA"
}
EOF

rm -rf "$WORK"
echo "[rootfs] done: $IMG ($SIZE bytes, sha256=$SHA)"
echo "[rootfs] manifest: $MANIFEST"
