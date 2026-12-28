#!/usr/bin/env bash
# Stage 3 verification harness:
#   - Compiles libasound_module_pcm_pocket.so (verifies zero libstdc++ dependency & exported symbol)
#   - Runs pocketlinux_host + libpocketlinux.so + mock_sound_daemon + real libasound client
#   - Verifies live DNS refresh message (D 9.9.9.9,1.1.1.1) updates /etc/resolv.conf
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="$ROOT/build/host"
WORK="$(mktemp -d "${TMPDIR:-/tmp}/plx-stage3.XXXXXXXX")"
RFS="$WORK/rootfs"

cmake -S "$ROOT" -B "$BUILD" -G Ninja -DCMAKE_BUILD_TYPE=Release >/dev/null
cmake --build "$BUILD"

mkdir -p "$RFS"/{bin,lib,lib64,tmp,dev/shm,proc,sys,etc,run/user/0,run/pocket,tests,usr/share}

echo "=== [3A] Build ALSA pocket PCM plugin (zero libstdc++) ==="
PLUGIN="$BUILD/libasound_module_pcm_pocket.so"
g++ -O2 -shared -fPIC -std=c++20 -Wall -Wextra -fno-exceptions -fno-rtti -nostdlib++ \
  "$ROOT/linux-drivers/alsa/pcm_pocket.cpp" -lasound -o "$PLUGIN"
nm -D "$PLUGIN" | grep -q "_snd_pcm_pocket_open"
if readelf -d "$PLUGIN" | grep -q "libstdc++"; then
  echo "FAIL: libasound_module_pcm_pocket.so unexpectedly depends on libstdc++" >&2
  exit 1
fi
echo "  symbol _snd_pcm_pocket_open exported, zero libstdc++ PASS"

echo "=== [3B] Build mock_sound_daemon and test_alsa_client ==="
g++ -O2 -std=c++20 -Wall -Wextra "$ROOT/tests/stage3/mock_sound_daemon.cpp" -lm -o "$BUILD/mock_sound_daemon"
gcc -O2 -Wall "$ROOT/tests/stage3/test_alsa_client.c" -lasound -lm -o "$RFS/tests/test_alsa_client"

ALSA_LIBDIR="$(pkg-config --variable=libdir alsa)"
mkdir -p "$RFS$ALSA_LIBDIR/alsa-lib"
cp "$PLUGIN" "$RFS$ALSA_LIBDIR/alsa-lib/libasound_module_pcm_pocket.so"
cp -a /usr/share/alsa "$RFS/usr/share/"

cat > "$RFS/etc/asound.conf" << 'EOF'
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
EOF

copy_deps() {
  ldd "$1" 2>/dev/null | awk '{for(i=1;i<=NF;i++) if($i ~ /^\//) print $i}' | while read -r lib; do
    if [[ -f "$lib" && ! -f "$RFS$lib" ]]; then
      mkdir -p "$(dirname "$RFS$lib")"
      cp -L "$lib" "$RFS$lib"
    fi
  done
}
copy_deps "$RFS/tests/test_alsa_client"
copy_deps "$PLUGIN"

echo "=== [3C] End-to-end ALSA -> sound.shm -> sound daemon + live DNS ==="
SOCK_NAME="plx-s3-$$"
export PLX_SOUND_RESULT="$WORK/sound.result"
trap '[[ -n "${HOST_PID:-}" ]] && kill "$HOST_PID" 2>/dev/null || true' EXIT

"$BUILD/pocketlinux_host" \
  --socket "$SOCK_NAME" \
  --root "$RFS" \
  --runtime "$BUILD/pocketlinux" \
  --sound "$BUILD/mock_sound_daemon" \
  --size 640x480 \
  --dpi 160 \
  --dns 8.8.8.8 \
  --log "$WORK/runtime.log" \
  --guest-cmd /tests/test_alsa_client \
  >"$WORK/guest.out" 2>"$WORK/host.log" &
HOST_PID=$!

# Connect to abstract socket and push live DNS update while session runs
python3 - "$SOCK_NAME" "$RFS/etc/resolv.conf" << 'PY'
import socket, sys, time
s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
deadline = time.time() + 5.0
while True:
    try:
        s.connect("\0" + sys.argv[1])
        break
    except OSError:
        if time.time() > deadline:
            raise
        time.sleep(0.05)
from pathlib import Path
path = Path(sys.argv[2])
def update(dns, expected):
    s.sendall(b"D " + dns.encode() + b"\n")
    for i in range(120):
        if path.read_text().splitlines() == expected:
            return
        time.sleep(0.005)
    raise AssertionError((expected, path.read_text()))
with path.open() as previous:
    update("2001:db8::1,invalid,10.0.0.5", ["nameserver 2001:db8::1", "nameserver 10.0.0.5"])
    assert previous.read() == "nameserver 8.8.8.8\n"
update("", [])
update("9.9.9.9,1.1.1.1", ["nameserver 9.9.9.9", "nameserver 1.1.1.1"])
s.close()
PY

wait "$HOST_PID"
# Wait briefly for mock_sound_daemon to flush result if still exiting
for _ in $(seq 1 30); do
  [[ -s "$PLX_SOUND_RESULT" ]] && break
  sleep 0.1
done

cat "$WORK/guest.out"
cat "$PLX_SOUND_RESULT"
grep -q "ALSA_CLIENT_PASS" "$WORK/guest.out"
grep -q "SOUND_DAEMON_PASS" "$PLX_SOUND_RESULT"
grep -q "nameserver 9.9.9.9" "$RFS/etc/resolv.conf"
echo "  resolv.conf live DNS refresh PASS"

rm -rf "$WORK"
echo "[stage3] ALL TESTS PASSED!"
