# Changelog

## Unreleased

- Respect guest file creation masks, existing permissions, links and inotify watches. Preserve private ownership metadata when copying extended attributes.
- Share SysV segments across applications launched by the same desktop host and keep independent consoles separate.
- Exercise package scripts, configuration upgrades and signed HTTPS downloads with Debian 13 APT. Default to HTTPS for new filesystem builds.
- Restore guest signal delivery, keep Wayland buffers alive after pool destruction and create a private Xauthority cookie per desktop. Test Labwc output, terminal input and Xwayland using the published ARM64 image.
- Preserve `/root` and `/home` during Debian reinstallation, recover interrupted transfers and validate ARM64 images before switching.
- Check PocketLinux release metadata, APK hashes, package names and versions. Send users to the PocketLinux issue tracker.
- Remove obsolete Windows installation resources and Direct3D sources. Add a distinct PocketLinux Test application label.
- Give standalone Debian sessions a clean login environment and build the native Linux ARM64 runner as a static PIE.
- Test Java installer recovery, ELF layout, static and dynamic glibc programs, and offline APT install, upgrade and removal on the published ARM64 filesystem.

## Plasma 0.6.0 RC6 Lab and Linux Desktop 0.1

[Android and Linux downloads](https://github.com/GHDD02/PocketLinux/releases/tag/plasma-0.6.0-rc6-lab) · [Changes since RC5](https://github.com/GHDD02/PocketLinux/compare/plasma-0.6.0-rc5-lab...plasma-0.6.0-rc6-lab)

- Add a Rust client with fullscreen, windowed mode, monitor selection and keyboard and mouse controls for the running Plasma session.
- Add an explicit foreground session on Android, with an ADB forward or experimental Android Open Accessory transport. The bridge shares Debian pixels only and releases held inputs at disconnect.
- Send lossless updates from the Wayland buffer, resize at connection and restore phone dimensions when the session ends. Keep the RC5 application ID, test signer and existing Debian image.
- Exercise full frames, damage, color order, mouse coordinates, keyboard input, connection loss and the X11 viewer against the Android emulator.

## Plasma 0.6.0 RC5 Lab

[Release and signed test APK](https://github.com/GHDD02/PocketLinux/releases/tag/plasma-0.6.0-rc5-lab) · [Changes since RC4](https://github.com/GHDD02/PocketLinux/compare/plasma-0.6.0-rc4...plasma-0.6.0-rc5-lab)

- Launch individual applications through Mesa virpipe and the on-demand Android GLES server with `pocket-gpu PROGRAM`. Use `pocket-gpu --check` to validate the renderer without launching a program. Keep KWin and Firefox on the existing software path.
- Compare 131,072 shader output pixels. On a timeout, mismatch or known software renderer, preserve the normal launch environment. Never retry a program that already started.
- Work around red and blue channel inversion on XR30 by requesting eight-bit channels for VirGL clients. Verify colors and motion in an actual Wayland window.
- Add a Russian and English graphics report under Display. Check eight 720p frames each for AVC, HEVC, VP9 and AV1, and report how Android classifies the selected MediaCodec decoder.
- Play a local file from Dolphin with the Android video player and return to KDE with Back. Handle the first installation even if the Android activity already had focus before KDE appeared.
- Reuse the Plasma RC1 image, app ID and test signing identity. Back up files before upgrading. Android can block downgrades and uninstalling removes the private Debian filesystem.

## Earlier desktop previews

- [Plasma RC4](https://github.com/GHDD02/PocketLinux/releases/tag/plasma-0.6.0-rc4) added OpenGL ES 3 presentation, partial texture updates and a fallback for software drivers.
- [Plasma RC3](https://github.com/GHDD02/PocketLinux/releases/tag/plasma-0.6.0-rc3) improved background frame pacing, session readiness and damage handling.
- [Plasma RC2](https://github.com/GHDD02/PocketLinux/releases/tag/plasma-0.6.0-rc2) added native display sizing and automatic Android keyboard activation in compatible Wayland clients.
- [Plasma RC1](https://github.com/GHDD02/PocketLinux/releases/tag/plasma-0.6.0-rc1) introduced the ARM64 Debian 13 image with Plasma 6.3.6, Firefox ESR and LibreOffice.
- [Xfce RC2](https://github.com/GHDD02/PocketLinux/releases/tag/xfce-0.5.0-rc2) provides the separate Xfce edition with its own image and application ID.

## v0.4.0 — Stage 4 (Hardware Vulkan GPU Bridge + Mesa Zink)

- Added multi-client `--listen <unix_sock_path>` mode (`SOCK_SEQPACKET` + per-client `SCM_RIGHTS` `memfd` ring) to `driver/vulkan/main.cpp` (`libpntvk.so`) and lowered its Android NDK target from API 33 to API 29 (`Android 10–16+`).
- Implemented clean-room POSIX Linux Vulkan ICD (`linux-drivers/vulkan/icd_pocket.cpp`, `libvulkan_pocket.so`) reusing `driver/vulkan/icd_client.cpp`, with `vkGetInstanceProcAddr`, `vkEnumerateDeviceExtensionProperties`, `vkGetDeviceQueue`, `*Properties2`/`*Features2`/`*MemoryProperties2`/`*QueueFamilyProperties2`, and `vk_pntRunTriangleTest`.
- Added `/usr/share/vulkan/icd.d/pocket_icd.aarch64.json`, `/usr/local/bin/plx-zink`, `libvulkan1`, `vulkan-tools`, and optional `POCKETLINUX_ZINK=1` session export in `scripts/make_debian_rootfs.sh`, with native ARM64 ICD compilation in `build-rootfs.yml`.
- Wired `on_vulkan_wake` (`"vulkan"` on `/run/pocket/control.sock`), `--vulkan`, `--gpu`, and automatic CPU fallback (`pixman`/`llvmpipe`) into `display/main.cpp`, `display/link_server.{hpp,cpp}`, `Kernel.java`, `Gpu.java` (now probing `libpntvk.so --probe`), and `Setup.java`.
- Added end-to-end Stage 4 host verification suite (`scripts/test_stage4.sh`, `tests/stage4/mock_vk_daemon.cpp`, `tests/stage4/test_vk_icd.c`) covering ICD calls, sequential multi-client connections, and `--gpu 0` CPU fallback, wired into `build-apk.yml`.

## v0.3.0 — Stage 3 (ALSA → AAudio Sound, Live DNS Sync, One-Tap Debian 13 Download)

- Added zero-`libstdc++` ALSA external PCM `ioplug` module (`linux-drivers/alsa/pcm_pocket.cpp`, `libasound_module_pcm_pocket.so`) supporting `S16_LE` and `FLOAT_LE` stereo 48 kHz with 10 ms `timerfd` polling and futex-backed `drain()`.
- Provisioned sparse `/run/pocket/sound.shm` (`driver/common/sound.hpp` ABI) and on-demand `libpntsound.so` supervision in `libpocketlinux_host.so`, with automatic mic permission trigger (`a\n`) on capture.
- Added live DNS refresh (`D <csv>` via `ConnectivityManager.NetworkCallback` in `Session.java` -> `/etc/resolv.conf` rewrite in `pocketlinux-host`).
- Added one-tap **«Скачать Debian 13»** download & SHA-256 verification flow in `Setup.java` fetching `manifest.json` + `debian13-arm64-labwc.tar.zst` directly from GitHub Releases.
- Added `scripts/test_stage3.sh` (ALSA client -> `sound.shm` -> mixer energy/RMS check + live DNS test) and embedded ARM64 `libasound_module_pcm_pocket.so` into `debian13-arm64-labwc.tar.zst` in `build-rootfs.yml`.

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
