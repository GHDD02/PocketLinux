#!/usr/bin/env bash
# Stage 4 verification harness:
#   - Compiles libvulkan_pocket.so (verifies exported Vulkan ICD entry points)
#   - Compiles mock_vk_daemon reusing driver/vulkan/daemon_loop.cpp & server_dispatch.cpp
#   - Test 4A: pocketlinux_host --vulkan mock_vk_daemon --gpu 1 -> guest test_vk_icd -> VK_ICD_PASS
#   - Test 4B: Sequential multi-client connections to one mock_vk_daemon
#   - Test 4C: pocketlinux_host --gpu 0 -> CPU_FALLBACK_PASS (no vk.sock, no VK_ICD_FILENAMES)
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="$ROOT/build/host"
WORK="/tmp/plx-stage4-test"
RFS="$WORK/rootfs"

cmake -S "$ROOT" -B "$BUILD" -G Ninja -DCMAKE_BUILD_TYPE=Release >/dev/null
cmake --build "$BUILD"

rm -rf "$WORK"
mkdir -p "$RFS"/{bin,lib,lib64,tmp,dev/shm,proc,sys,etc,run/user/0,run/pocket,usr/lib/pocket,usr/share/vulkan/icd.d}

echo "=== [4A] Build libvulkan_pocket.so, mock_vk_daemon, and test_vk_icd ==="
ICD="$BUILD/libvulkan_pocket.so"
g++ -O2 -shared -fPIC -std=c++20 -Wall -Wextra -Wno-unused-parameter -fno-rtti -fvisibility=hidden \
  -I"$ROOT/driver/vulkan" -I"$ROOT/driver/common" \
  "$ROOT/linux-drivers/vulkan/icd_pocket.cpp" \
  "$ROOT/driver/vulkan/icd_client.cpp" \
  -lpthread -o "$ICD"

nm -D "$ICD" | grep -q "vk_icdNegotiateLoaderICDInterfaceVersion"
nm -D "$ICD" | grep -q "vk_icdGetInstanceProcAddr"
nm -D "$ICD" | grep -q "vk_icdGetPhysicalDeviceProcAddr"
echo "  ICD exports verified PASS"

g++ -O2 -std=c++20 -Wall -Wextra -Wno-unused-parameter \
  -I"$ROOT/driver/vulkan" -I"$ROOT/driver/common" \
  "$ROOT/tests/stage4/mock_vk_daemon.cpp" \
  "$ROOT/driver/vulkan/daemon_loop.cpp" \
  "$ROOT/driver/vulkan/server_dispatch.cpp" \
  -o "$BUILD/mock_vk_daemon"

gcc -O2 -Wall -Wextra "$ROOT/tests/stage4/test_vk_icd.c" -ldl -o "$RFS/bin/test_vk_icd"
cp "$ICD" "$RFS/usr/lib/pocket/libvulkan_pocket.so"
cp "$ROOT/linux-drivers/vulkan/pocket_icd.aarch64.json" "$RFS/usr/share/vulkan/icd.d/pocket_icd.aarch64.json"
cp /bin/sh "$RFS/bin/sh"

copy_deps() {
  ldd "$1" 2>/dev/null | awk '{for(i=1;i<=NF;i++) if($i ~ /^\//) print $i}' | while read -r lib; do
    if [[ -f "$lib" && ! -f "$RFS$lib" ]]; then
      mkdir -p "$(dirname "$RFS$lib")"
      cp -L "$lib" "$RFS$lib"
    fi
  done
}
copy_deps "$RFS/bin/test_vk_icd"
copy_deps "$ICD"
copy_deps "$RFS/bin/sh"

echo "=== [4A] End-to-end guest Vulkan ICD <-> pocketlinux_host <-> mock_vk_daemon ==="
"$BUILD/pocketlinux_host" \
  --socket "plx-s4a-$$" \
  --root "$RFS" \
  --runtime "$BUILD/pocketlinux" \
  --vulkan "$BUILD/mock_vk_daemon" \
  --gpu 1 \
  --size 640x480 \
  --dpi 160 \
  --log "$WORK/s4a.runtime.log" \
  --guest-cmd /bin/test_vk_icd /usr/lib/pocket/libvulkan_pocket.so \
  >"$WORK/s4a.out" 2>"$WORK/s4a.host.log"
cat "$WORK/s4a.out"
grep -q "VK_ICD_PASS" "$WORK/s4a.out"

echo "=== [4B] Sequential multi-client connections to one mock_vk_daemon ==="
"$BUILD/pocketlinux_host" \
  --socket "plx-s4b-$$" \
  --root "$RFS" \
  --runtime "$BUILD/pocketlinux" \
  --vulkan "$BUILD/mock_vk_daemon" \
  --gpu 1 \
  --size 640x480 \
  --dpi 160 \
  --log "$WORK/s4b.runtime.log" \
  --guest-cmd /bin/sh -c 'test "$POCKETLINUX_GPU" = 1 && /bin/test_vk_icd /usr/lib/pocket/libvulkan_pocket.so && /bin/test_vk_icd /usr/lib/pocket/libvulkan_pocket.so' \
  >"$WORK/s4b.out" 2>"$WORK/s4b.host.log"
cat "$WORK/s4b.out"
test "$(grep -c "VK_ICD_PASS" "$WORK/s4b.out")" -eq 2
echo "  multi-client PASS"

echo "=== [4C] CPU fallback when --gpu 0 ==="
"$BUILD/pocketlinux_host" \
  --socket "plx-s4c-$$" \
  --root "$RFS" \
  --runtime "$BUILD/pocketlinux" \
  --vulkan "$BUILD/mock_vk_daemon" \
  --gpu 0 \
  --size 640x480 \
  --dpi 160 \
  --log "$WORK/s4c.runtime.log" \
  --guest-cmd /bin/sh -c 'test "$POCKETLINUX_GPU" = 0 && test -z "${VK_ICD_FILENAMES:-}" && test ! -S /run/pocket/vk.sock && echo CPU_FALLBACK_PASS' \
  >"$WORK/s4c.out" 2>"$WORK/s4c.host.log"
cat "$WORK/s4c.out"
grep -q "CPU_FALLBACK_PASS" "$WORK/s4c.out"

rm -rf "$WORK"
echo "[stage4] ALL TESTS PASSED!"
