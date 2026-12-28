# Changelog

## v0.2.0 — Stage 0, 1 & 2 (GUI MVP + GitHub Actions CI)

- Forked and cleaned `everettjf/PocketNT v0.2.5` (GPL-3.0) into `PocketLinux` (`com.pocketlinux.app`), preserving `driver/sound`, `driver/vulkan`, `driver/gl`, and the Gradle-free Android APK build (`targetSdkVersion=36`, API 29+ verified by `check_api.py`).
- Implemented freestanding `libpocketlinux.so` user-space Linux runtime:
  - Selective `seccomp`-BPF filter with 4 GiB-split IP allowlist and `mprotect(PROT_EXEC)` / `clone(CLONE_VM|CLONE_VFORK)` filtering.
  - User-space ELF64 + nested `#!` loader with dynamic `AT_PAGESZ` (4 KB / 16 KB page support).
  - Host glibc `rseq` unregister + guest `-ENOSYS` trap for crash-free nested `execve`.
  - `vfork` / `clone3` / non-thread `clone(CLONE_VM|CLONE_VFORK)` converted to COW fork.
  - Virtual rootfs path rewriter, live `getcwd` for `AT_FDCWD`, long `AF_UNIX` path fallback via `O_PATH` + `/proc/self/fd`, `inotify_add_watch` rewriting, `fakeroot` xattrs (`user.plx.stat`) with `O_CREAT` mode preservation, and SysV SHM emulation.
- Implemented `libpocketlinux_host.so` Wayland compositor bridge + session supervisor:
  - Compatible with PocketNT `Link.java` abstract Unix socket + `SCM_RIGHTS` `memfd` (`XRGB8888`) protocol and `h\n` replay on late connect.
  - Embedded `us,ru` XKB keymap with exact 162-entry ASCII + Cyrillic codepoint mapping and Windows VK -> evdev translation.
  - Bidirectional UTF-8 clipboard, server-side decorations (`zxdg_decoration_manager_v1`), relative pointer, pointer constraints, idle inhibit, `wl_pointer.set_cursor`, dynamic resize, and `/run/pocket/control.sock` (`xdg-open`).
- Implemented `libplxsetup.so` streaming `.tar.zst` / `.tar.gz` / `.tar` extractor with vendored Zstandard v1.5.7 decoder, SHA-256 verification, and `user.plx.stat` xattr preservation, wired into `Setup.java`.
- Added `scripts/make_debian_rootfs.sh` for reproducible Debian 13 (Trixie) ARM64 (`labwc` + `waybar` + `fuzzel` + `foot` + `pcmanfm` + `xwayland`) rootfs generation.
- Added GitHub Actions workflows for host tests, Android ARM64 APK build/release (`build-apk.yml`), and ARM64 Debian 13 rootfs build (`build-rootfs.yml`).
