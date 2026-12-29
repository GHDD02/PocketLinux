#!/usr/bin/env bash
# Build on an isolated native ARM64 Linux builder with mmdebstrap.
set -euo pipefail
cd "$(dirname "$0")/.."
[[ "$(uname -m)" == aarch64 && $EUID == 0 ]] || { echo "Requires root on ARM64 build host"; exit 1; }
profile=${1:-xfce}
[[ "$profile" == xfce || "$profile" == plasma ]] || exit 2
src="$PWD/desktop/$profile"
out="$PWD/build/$profile"
mkdir -p "$out"
work="$(mktemp -d "$out/build.XXXXXX")"
trap 'rm -rf "$work"' EXIT
root="$work/root"
export DEBIAN_FRONTEND=noninteractive
# Ubuntu runners may carry only the Bookworm keys. Bootstrap the Trixie
# keyring from the package hash in Debian's signed trixie/main Packages.
curl -fsSL --retry 3 https://deb.debian.org/debian/pool/main/d/debian-archive-keyring/debian-archive-keyring_2025.1_all.deb -o "$work/keys.deb"
echo "9ea7778e443144ca490668737a8ab22dd3e748bb99e805e22ec055abeb3c7fac  $work/keys.deb" | sha256sum -c
dpkg-deb -x "$work/keys.deb" "$work/keys"
mapfile -t sources < "$src/sources.list"
mmdebstrap --mode=root --variant=standard --architectures=arm64 \
  --keyring="$work/keys/usr/share/keyrings/debian-archive-keyring.gpg" \
  --aptopt='Acquire::Retries "3"' --aptopt='APT::Install-Recommends "false"' \
  --include="$(paste -sd, "$src/packages")" trixie "$root" "${sources[@]}"
install -Dm755 "$src/pocketlinux-session" "$root/usr/local/bin/pocketlinux-session"
install -m644 "$src/sources.list" "$root/etc/apt/sources.list"
mkdir -p "$root"/{dev/shm,run/user/0,run/pocket,mnt/phone}
chmod 700 "$root/run/user/0"
printf 'KEYMAP=us\n' > "$root/etc/vconsole.conf"
printf 'ru_RU.UTF-8 UTF-8\nen_US.UTF-8 UTF-8\n' > "$root/etc/locale.gen"
chroot "$root" locale-gen
printf 'APT::Sandbox::User "root";\nAcquire::Retries "3";\n' > "$root/etc/apt/apt.conf.d/99pocketlinux"
# Only these two device drivers come from PocketLinux.
drivers="$root/usr/lib/aarch64-linux-gnu"
install -Dm644 "$out/libasound_module_pcm_pocket.so" "$drivers/alsa-lib/libasound_module_pcm_pocket.so"
install -Dm644 "$out/libvulkan_pocket.so" "$drivers/libvulkan_pocket.so"
cat > "$root/etc/asound.conf" <<'PCM'
pcm.pocket { type pocket }
pcm.!default { type plug slave.pcm "pocket" }
ctl.!default { type null }
PCM
mkdir -p "$root/usr/share/vulkan/icd.d"
echo '{"file_format_version":"1.0.0","ICD":{"library_path":"/usr/lib/aarch64-linux-gnu/libvulkan_pocket.so","api_version":"1.3.0"}}' > "$root/usr/share/vulkan/icd.d/pocket_icd.aarch64.json"
test -z "$(chroot "$root" dpkg --audit)"
chroot "$root" apt-get check
chroot "$root" dpkg-query -W -f='${Package}\t${Version}\t${Architecture}\t${Status}\n' > "$out/packages.tsv"
awk -F '\t' '$4=="install ok installed" {print $1}' "$out/packages.tsv" > "$work/installed"
if grep -Fvx -f "$work/installed" "$src/packages"; then echo "Missing desktop packages"; exit 1; fi
rm -f "$root/etc/machine-id" "$root/var/lib/dbus/machine-id" "$root/etc/resolv.conf"
rm -rf "$root/var/cache/apt/archives/"* "$root/var/lib/apt/lists/"* "$root/tmp/"*
ln -s /etc/machine-id "$root/var/lib/dbus/machine-id"
name=debian13-arm64-$profile.tar.zst
bytes=$(du -sb "$root" | cut -f1)
# Android app storage may reject hard links. Store all members independently.
tar -C "$root" --numeric-owner --hard-dereference -cf - . | zstd -T2 -6 -o "$work/$name"
mv "$work/$name" "$out/$name"
cd "$out"
sha256sum "$name" > "$name.sha256"
printf '{"name":"debian13-arm64-%s","suite":"trixie","arch":"arm64","file":"%s","size":%s,"unpacked":%s,"sha256":"%s"}\n' \
   "$profile" "$name" "$(stat -c%s "$name")" "$bytes" "$(cut -d' ' -f1 "$name.sha256")" | tee manifest.json
