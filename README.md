# PocketLinux

**Run Debian 13 (Trixie) ARM64 with Labwc (Wayland) + Xwayland natively on Android — no root, no VM, no `ptrace` (`PRoot`).**

PocketLinux is a fork and modernization of [everettjf/PocketNT v0.2.5](https://github.com/everettjf/PocketNT/releases/tag/v0.2.5) (GPL-3.0). Instead of emulating Windows NT, PocketLinux uses a lightweight user-space Linux runtime (`libpocketlinux.so`) combining selective `seccomp`-BPF, a freestanding `SIGSYS` handler, a user-space ELF64/`#!` loader, `fakeroot` over `user.plx.stat` xattrs, and SysV SHM emulation — plus a minimal Wayland compositor bridge (`libpocketlinux_host.so`) wired to PocketNT's battle-tested Android shell.

## Key Features (v0.2.0)

- **Selective `seccomp`-BPF + User-Space ELF Loader (`libpocketlinux.so`):** Hot-path syscalls (`read`, `write`, `futex`, `epoll_*`, `mmap`, `clock_gettime`) execute directly on the Android Linux kernel with near-zero overhead. Supports 4 KB and 16 KB page sizes dynamically (`AT_PAGESZ`), handles `rseq` cleanly, converts `vfork`/`clone3`/`clone(CLONE_VM|CLONE_VFORK)` to COW fork, and supports nested `#!` scripts, `fakeroot`, `/proc/self/exe`, long `AF_UNIX` paths, `inotify_add_watch`, and SysV SHM.
- **Wayland Display Bridge (`libpocketlinux_host.so`):** Connects unmodified Debian `labwc` (`wlroots`, `WLR_BACKENDS=wayland`, `WLR_RENDERER=pixman`) to Android `PanelView` over PocketNT's `memfd` (`XRGB8888`) zero-conversion protocol. Includes embedded `us,ru` XKB keymap, bidirectional UTF-8 clipboard, pointer/wheel/relative pointer/constraints, SSD decoration, idle inhibit, dynamic resize, and `/run/pocket/control.sock` for `xdg-open`.
- **Streaming Rootfs Extractor (`libplxsetup.so`):** Extracts `.tar.zst` (vendored Zstandard v1.5.7 decoder), `.tar.gz`, and `.tar` archives with SHA-256 verification and `user.plx.stat` xattr preservation (`uid`/`gid`/`mode`/device stubs).
- **Android 10–16+ Compatibility:** `minSdkVersion=26` (runtime API 29+), `targetSdkVersion=36`, built without Gradle (`aapt2` + `javac` + `d8` + `check_api.py` + `apksigner`).
- **Low Process Count:** Designed to stay well below Android 12+'s 32-process Phantom Process Killer limit (`labwc` + `waybar` + `dbus-daemon` + `pocketlinux-host`).

## Install

1. Download `PocketLinux.apk` from [GitHub Releases](https://github.com/GHDD02/PocketLinux/releases) and install on an ARM64 Android 10+ device:
   ```bash
   adb install -r PocketLinux.apk
   ```
2. Download or build `debian13-arm64-labwc.tar.zst` (available as a release asset or GitHub Actions artifact from `build-rootfs.yml`), then push it to the app's external files directory:
   ```bash
   adb push debian13-arm64-labwc.tar.zst \
     /sdcard/Android/data/com.pocketlinux.app/files/rootfs.tar.zst
   ```
3. Open **PocketLinux** and tap **«Установить rootfs»** (or select the archive via the system file picker).

## Build Locally

Requirements: Linux x86_64/arm64, OpenJDK 21, CMake, Ninja, `zip`, Android SDK (`platforms;android-36`, `build-tools;35.0.0`, `ndk;29.0.14206865`).

```bash
# Run Stage 1 & Stage 2 host verification suites
./scripts/test_stage1.sh
./scripts/test_stage2.sh

# Build all 6 ARM64 native binaries and signed APK
./scripts/build_apk.sh
# Output: build-apk/PocketLinux.apk

# Build Debian 13 (Trixie) ARM64 rootfs archive (requires mmdebstrap, zstd)
./scripts/make_debian_rootfs.sh
# Output: build-rootfs/debian13-arm64-labwc.tar.zst
```

## Roadmap

- [x] **Stage 0:** PocketNT v0.2.5 fork, cleanup, Gradle-free APK build & API 29+ check
- [x] **Stage 1:** `libpocketlinux.so` (selective `seccomp`, ELF64/`#!` loader, `fakeroot`, SysV SHM, `rseq`, `vfork`/`clone3`)
- [x] **Stage 2:** `libpocketlinux_host.so` Wayland bridge (US+RU XKB, clipboard, resize, `xdg-open`), `libplxsetup.so` extractor, `Setup.java` UI, `make_debian_rootfs.sh`, GitHub Actions CI & Releases
- [x] **Stage 3:** Audio (`libasound_module_pcm_pocket.so` → `libpntsound.so` AAudio mixer), live DNS sync, one-tap Debian 13 download
- [ ] **Stage 4:** Hardware GPU acceleration (`libvulkan_pocket.so` → `libpntvk.so` + Mesa Zink)

## License & Attribution

Licensed under **GNU GPL v3.0** — see [LICENSE](LICENSE) and [NOTICE](NOTICE).

- Forked from [everettjf/PocketNT v0.2.5](https://github.com/everettjf/PocketNT/releases/tag/v0.2.5) (GPL-3.0).
- Vendors single-file Zstandard decoder (`setup/third_party/zstddeclib.c`) from [facebook/zstd v1.5.7](https://github.com/facebook/zstd) (BSD-3-Clause / GPL-2.0).
- Android launcher icon robot attribution: CC BY 3.0.
