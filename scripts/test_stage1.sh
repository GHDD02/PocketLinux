#!/usr/bin/env bash
# Stage 1 verification harness on Linux host (x86_64 or aarch64).
# Builds pocketlinux + minimal isolated rootfs and runs the runtime regression suite.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="$ROOT/build/host"
WORK="$(mktemp -d "${TMPDIR:-/tmp}/plx-stage1.XXXXXXXX")"
trap 'rm -rf "$WORK"' EXIT
RFS="$WORK/rootfs"
mkdir "$WORK/phone"

cmake -S "$ROOT" -B "$BUILD" -G Ninja -DCMAKE_BUILD_TYPE=Release >/dev/null
cmake --build "$BUILD"
PLX="$BUILD/pocketlinux"

echo "[stage1] building minimal isolated rootfs at $RFS"
mkdir -p "$RFS"/{bin,usr/bin,lib,lib64,tmp,dev/shm,proc,sys,etc,tests}

copy_bin() {
  local src="$1"
  local dst="$RFS$2"
  mkdir -p "$(dirname "$dst")"
  cp -L "$src" "$dst"
  ldd "$src" 2>/dev/null | awk '{for(i=1;i<=NF;i++) if($i ~ /^\//) print $i}' | while read -r lib; do
    if [[ -f "$lib" && ! -f "$RFS$lib" ]]; then
      mkdir -p "$(dirname "$RFS$lib")"
      cp -L "$lib" "$RFS$lib"
    fi
  done
}

# Copy basic utilities
copy_bin /bin/sh /bin/sh
copy_bin /bin/echo /bin/echo
copy_bin /bin/true /bin/true
copy_bin /bin/ls /bin/ls
copy_bin /usr/bin/wc /usr/bin/wc
copy_bin /usr/bin/id /usr/bin/id
copy_bin /usr/bin/env /usr/bin/env
copy_bin /bin/cat /bin/cat
copy_bin /bin/cp /bin/cp
# Ensure /bin/env exists for #!/usr/bin/env scripts
if [[ ! -f "$RFS/bin/env" ]]; then ln -sf /usr/bin/env "$RFS/bin/env"; fi

# Populate test data + symlinks + nested shebang scripts
echo "INSIDE_ROOTFS" > "$RFS/secret.txt"
ln -sf /secret.txt "$RFS/tests/abs_link"
ln -sf ../secret.txt "$RFS/tests/rel_link"

cat > "$RFS/tests/inner.sh" << 'EOF'
#!/bin/sh
echo "SHEBANG_OK:$1"
EOF
chmod +x "$RFS/tests/inner.sh"

cat > "$RFS/tests/outer.sh" << 'EOF'
#!/tests/inner.sh
EOF
chmod +x "$RFS/tests/outer.sh"

# Compile test binaries (dynamic, using guest glibc/ld-linux!)
for name in test_paths test_fakeroot test_sysvshm test_guard test_bench test_spawn test_libc test_altstack test_vfs test_platform_trap; do
  gcc -O2 -Wall -pthread "$ROOT/tests/stage1/${name}.c" -o "$RFS/tests/${name}"
  # Copy any extra runtime libraries needed by compiled test
  ldd "$RFS/tests/${name}" 2>/dev/null | awk '{for(i=1;i<=NF;i++) if($i ~ /^\//) print $i}' | while read -r lib; do
    if [[ -f "$lib" && ! -f "$RFS$lib" ]]; then
      mkdir -p "$(dirname "$RFS$lib")"
      cp -L "$lib" "$RFS$lib"
    fi
  done
done

echo "=== [1/8] Basic execution (/bin/true, /bin/echo, /bin/sh) ==="
timeout 10 "$RFS/tests/test_platform_trap" "$PLX" --root "$RFS" -- /tests/test_platform_trap
"$PLX" --root "$RFS" -- /bin/true
OUT=$("$PLX" --root "$RFS" -- /bin/echo hello_pocketlinux)
echo "  echo -> $OUT"
[[ "$OUT" == "hello_pocketlinux" ]]
OUT=$("$PLX" --root "$RFS" -- /bin/sh -c 'ls / | wc -l')
echo "  ls / | wc -l -> $OUT"
[[ "$OUT" -ge 5 ]]

echo "=== [2/8] fork + vfork + posix_spawn + execve + pipes + nested shebang ==="
OUT=$("$PLX" --root "$RFS" -- /tests/inner.sh arg42)
echo "  inner.sh -> $OUT"
[[ "$OUT" == "SHEBANG_OK:arg42" ]]
OUT=$("$PLX" --root "$RFS" -- /tests/outer.sh)
echo "  outer.sh -> $OUT"
[[ "$OUT" == "SHEBANG_OK:/tests/outer.sh" ]]
PIPE_OUT=$("$PLX" --root "$RFS" -- /bin/sh -c '/bin/echo A && /bin/echo B | /usr/bin/wc -l')
echo "  sh pipeline -> $(echo "$PIPE_OUT" | tr '\n' ' ')"
[[ "$(echo "$PIPE_OUT" | sed -n '1p')" == "A" ]]
[[ "$(echo "$PIPE_OUT" | sed -n '2p' | tr -d ' ')" == "1" ]]
"$PLX" --root "$RFS" -- /tests/test_spawn

echo "=== [3/8] /proc/self/exe, symlinks, .. escape guard ==="
"$PLX" --root "$RFS" -- /tests/test_paths

echo "=== [4/8] fakeroot + user.plx.stat xattr ==="
ID_OUT=$("$PLX" --root "$RFS" -- /usr/bin/id)
echo "  id -> $ID_OUT"
echo "$ID_OUT" | grep -q "uid=0"
"$PLX" --root "$RFS" -- /tests/test_fakeroot
"$PLX" --root "$RFS" --phone "$WORK/phone" -- /tests/test_vfs
python3 - "$WORK/phone/shared" <<'PYTHON'
import os, sys
assert 'user.plx.stat' not in os.listxattr(sys.argv[1])
assert os.stat(sys.argv[1]).st_mode & 0o777 == 0o400
PYTHON

echo "=== [5/8] SysV SHM across fork, desktop launches and independent sessions ==="
"$PLX" --root "$RFS" -- /tests/test_sysvshm
python3 "$ROOT/tests/stage1/test_session_shm.py" "$BUILD" "$RFS"

echo "=== [6/8] SIGSYS & nested seccomp guard ==="
"$PLX" --root "$RFS" -- /tests/test_guard

echo "=== [7/8] Debian environment, glibc TLS, signals, page size and execveat ==="
HOME=/host-only PLX_HOST_MARKER=yes "$PLX" --root "$RFS" -- /bin/sh -ec '
  test "$HOME" = /root
  test "$USER" = root
  test "$LOGNAME" = root
  test -z "$PLX_HOST_MARKER"
'
env -i HOME=/root PLX_HOST_MARKER=yes "$PLX" --root "$RFS" --inherit-env -- /bin/sh -ec '
  test "$PLX_HOST_MARKER" = yes
'
"$PLX" --root "$RFS" -- /tests/test_libc
"$PLX" --root "$RFS" -- /tests/test_altstack
gcc -O2 -Wall -pthread -static -no-pie "$ROOT/tests/stage1/test_libc.c" -o "$RFS/tests/test_static"
"$PLX" --root "$RFS" -- /tests/test_static

echo "=== [8/8] Hot-path benchmark (100k getpid + read) ==="
"$PLX" --root "$RFS" -- /tests/test_bench

echo "[stage1] ALL 8 TESTS PASSED!"
