#!/usr/bin/env bash
# Stage 2 verification harness:
#   2A: plxsetup (.tar.zst, .tar.gz, SHA-256 pass/fail, user.plx.stat xattr)
#   2B: pocketlinux-host + libpocketlinux.so + real libwayland-client/libxkbcommon + mock_link.py
#   2C: syntax check of scripts/make_debian_rootfs.sh
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="$ROOT/build/host"
WORK="/tmp/plx-stage2-test"
RFS="$WORK/rootfs"

cmake -S "$ROOT" -B "$BUILD" -G Ninja -DCMAKE_BUILD_TYPE=Release >/dev/null
cmake --build "$BUILD"
g++ -std=c++17 -Wall -O2 -I"$ROOT/display" "$ROOT/tests/stage2/test_damage.cpp" -o "$BUILD/test_damage"
"$BUILD/test_damage"

rm -rf "$WORK"
mkdir -p "$WORK/src/bin" "$WORK/src/etc" "$WORK/out_zst" "$WORK/out_gz" "$RFS"/{bin,lib,lib64,tmp,dev/shm,proc,sys,etc,run/user/0,run/pocket,tests}

echo "=== [2A] plxsetup (.tar.zst, .tar.gz, SHA-256, user.plx.stat xattr) ==="
printf "hello_plxsetup\n" > "$WORK/src/etc/secret.txt"
ln -sf /etc/secret.txt "$WORK/src/etc/link.txt"
chmod 04755 "$WORK/src/etc/secret.txt" 2>/dev/null || chmod 0755 "$WORK/src/etc/secret.txt"
tar --owner=0 --group=0 --mode='4755' -cf "$WORK/test.tar" -C "$WORK/src" .
zstd -q -f "$WORK/test.tar" -o "$WORK/test.tar.zst"
gzip -c "$WORK/test.tar" > "$WORK/test.tar.gz"
SHA_ZST="$(sha256sum "$WORK/test.tar.zst" | awk '{print $1}')"
SHA_GZ="$(sha256sum "$WORK/test.tar.gz" | awk '{print $1}')"

"$BUILD/plxsetup" --extract "$WORK/test.tar.zst" --dest "$WORK/out_zst" --sha256 "$SHA_ZST"
cat "$WORK/test.tar.gz" | "$BUILD/plxsetup" --extract - --dest "$WORK/out_gz" --sha256 "$SHA_GZ"

# Verify SHA-256 mismatch is rejected with exit code 2
if "$BUILD/plxsetup" --extract "$WORK/test.tar.zst" --dest "$WORK/out_bad" --sha256 "0000000000000000000000000000000000000000000000000000000000000000" 2>/dev/null; then
  echo "FAIL: plxsetup accepted bad SHA-256" >&2
  exit 1
fi

# A matching download digest cannot compensate for a failed local write.
mkdir -p "$WORK/out_conflict/etc/secret.txt"
if "$BUILD/plxsetup" --extract "$WORK/test.tar.zst" --dest "$WORK/out_conflict" --sha256 "$SHA_ZST" 2>/dev/null; then
  echo "FAIL: plxsetup accepted an incomplete installation" >&2
  exit 1
fi

# Verify extracted content, symlink, and user.plx.stat xattr (magic=0x504C5853, mode includes 04755)
[[ "$(cat "$WORK/out_zst/etc/secret.txt")" == "hello_plxsetup" ]]
[[ "$(readlink "$WORK/out_zst/etc/link.txt")" == "/etc/secret.txt" ]]
python3 - "$WORK/out_zst/etc/secret.txt" << 'PY'
import os, struct, sys
xa = os.getxattr(sys.argv[1], "user.plx.stat")
magic, uid, gid, mode = struct.unpack("<4I", xa)
assert magic == 0x504C5853, hex(magic)
assert uid == 0 and gid == 0, (uid, gid)
assert (mode & 0o4755) == 0o4755, oct(mode)
print(f"  xattr verified: magic={hex(magic)} uid={uid} gid={gid} mode={oct(mode)}")
PY
echo "  plxsetup PASS"

echo "=== [2B] pocketlinux-host + libpocketlinux.so + libwayland-client/libxkbcommon ==="
gcc -O2 -Wall "$ROOT/tests/stage2/test_wl_client.c" -lwayland-client -lxkbcommon -o "$RFS/tests/test_wl_client"
ldd "$RFS/tests/test_wl_client" | awk '{for(i=1;i<=NF;i++) if($i ~ /^\//) print $i}' | while read -r lib; do
  if [[ -f "$lib" && ! -f "$RFS$lib" ]]; then
    mkdir -p "$(dirname "$RFS$lib")"
    cp -L "$lib" "$RFS$lib"
  fi
done

SOCK_NAME="plx-test-$$"
HOST_LOG="$WORK/host.log"
trap '[[ -n "${HOST_PID:-}" ]] && kill "$HOST_PID" 2>/dev/null || true' EXIT
"$BUILD/pocketlinux_host" \
  --socket "$SOCK_NAME" \
  --root "$RFS" \
  --runtime "$BUILD/pocketlinux" \
  --size 640x480 \
  --dpi 160 \
  --dns 8.8.8.8,1.1.1.1 \
  --log "$WORK/runtime.log" \
  --guest-cmd /tests/test_wl_client \
  >"$WORK/guest.out" 2>"$HOST_LOG" &
HOST_PID=$!

python3 "$ROOT/tests/stage2/mock_link.py" "$SOCK_NAME" "$RFS/run/pocket/control.sock"
wait "$HOST_PID"
cat "$WORK/guest.out"
grep -q "WL_CLIENT_PASS" "$WORK/guest.out"
grep -q "nameserver 8.8.8.8" "$RFS/etc/resolv.conf"
echo "  Wayland + Link bridge PASS"

echo "=== [2C] make_debian_rootfs.sh syntax check ==="
bash -n "$ROOT/scripts/make_debian_rootfs.sh"
echo "  make_debian_rootfs.sh syntax PASS"

rm -rf "$WORK"
echo "[stage2] ALL TESTS PASSED!"
