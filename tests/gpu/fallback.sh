# The AVD exposes software GLES. An opt-in request must still start the
# application exactly once, without forcing a software renderer through virpipe.
guest test -x files/rootfs/usr/local/bin/pocket-gpu
if guest test -e files/rootfs/run/pocket/virgl.sock; then exit 1; fi
timeout 28 adb shell "run-as $id $lib/libpocketlinux.so --root files/rootfs -- /usr/bin/python3 -IS /usr/local/bin/pocket-gpu /usr/bin/env" > "$work/driver.txt" 2>&1
grep -E 'DEBIAN_|VirGL unavailable' "$work/driver.txt"
grep -q 'VirGL unavailable' "$work/driver.txt"
if grep -q '^GALLIUM_DRIVER=virpipe' "$work/driver.txt"; then exit 1; fi
echo PLASMA_GPU_FALLBACK_PASS
