# PocketLinux

PocketLinux runs an ARM64 Debian 13 (Trixie) userspace on the Android Linux kernel. The project adapts the Android interface and device bridges from [PocketNT v0.2.5](https://github.com/everettjf/PocketNT/releases/tag/v0.2.5). No Android root access is required.

This development branch starts from [PocketLinux v0.4.0](https://github.com/GHDD02/PocketLinux/releases/tag/v0.4.0). Changes here apply to builds from this branch. Existing release APKs retain their original installer and update behavior.

## Debian 13 Xfce on Android

**PocketLinux Xfce** (`com.pocketlinux.app.xfce`) has its own private data directory. It can coexist with PocketLinux and PocketLinux Test. Removing the app deletes its private Debian files.

1. Download only [PocketLinux-Xfce-arm64.apk](https://github.com/GHDD02/PocketLinux/releases/download/xfce-0.5.0-rc2/PocketLinux-Xfce-arm64.apk) from the [Xfce preview](https://github.com/GHDD02/PocketLinux/releases/tag/xfce-0.5.0-rc2). Use an ARM64 phone with Android 10 or later and 5 GB of free internal storage.
2. Open the app and tap **Установить Debian 13**. The first installation downloads 916 MB. The app verifies the pinned SHA-256 digest, extracts into a staging directory, checks the Debian files and opens Xfce. Subsequent launches use the existing installation.
3. If the connection drops, the app retries automatically. If interrupted for longer, reopen the app and tap **Продолжить установку**. **Из файла** is an optional offline import of the exact same archive.
4. Use **Applications** on the top panel for Thunar, Terminal and LibreOffice. Phone storage access is optional and available in the side menu. The Debian root account is simulated inside the app. Android permissions still apply to shared phone files at `/mnt/phone`.

This is a test build signed with the same test certificate as the previous Xfce APK. Back up important files before reinstalling. The installer preserves `/root` and `/home` when replacing the Debian system. Removing the app deletes all private files.

[The image recipe](scripts/make_xfce_rootfs.sh) uses mmdebstrap, signed [Debian repositories](desktop/xfce/sources.list) for Trixie, updates and security, and [an explicit package list](desktop/xfce/packages) including `task-xfce-desktop`. The builder selects the desktop applications explicitly and skips automatic installation of recommended packages. PocketLinux packages this userspace for Android, adds its launcher and device bridges, and starts the experimental Xfce 4.20 Wayland session with Labwc. Xfce supplies the panel, desktop, menus and settings. The Android kernel stays in control. There is no separate kernel boot, systemd as PID 1 or display manager login. PocketLinux builds the archive for its Android runtime. Debian distributes the underlying packages.

On a fresh RC2 installation, the Xfce browser shortcut opens Firefox ESR. To update RC1, install the new APK over it. Both versions use the same [Debian archive](https://github.com/GHDD02/PocketLinux/releases/tag/xfce-0.5.0-rc1), so an installed desktop does not need another download. Existing Xfce preferences are preserved. If the shortcut still opens NetSurf, use **Applications → Internet → Firefox ESR** or select Firefox in Xfce's **Default Applications** settings. NetSurf remains available as a lightweight alternative with limited JavaScript support.

The runtime now keeps large path buffers outside the signal stack supplied by browser threads. A regression test reproduces Firefox's 16 KiB stack with protected pages. The [desktop check](tests/xfce/browser.html) opens the browser through Xfce and checks the rendered result of asynchronous JavaScript, JSON parsing and an HTTPS image download from www.debian.org. See [browser security limitations](SECURITY.md) before browsing.

The Debian wallpaper uses a separate Wayland client on this nested output. Disable **Debian wallpaper on Wayland** in Xfce Session and Startup to stop it on the next login.

The Xfce startup check waits for a new Wayland frame with visible content and a reply from the Xfce session manager, panel and desktop on the session bus. The autostart check uses the owner of each bus name, so it cannot launch a missing component.

To build this preview from source, configure the Android SDK, NDK and APK signing keystore and run:

```bash
POCKETLINUX_APP_ID=com.pocketlinux.app.xfce ./scripts/build_apk.sh
```

The URL, exact length and SHA-256 for the ARM64 image are pinned in [the build script](scripts/build_apk.sh). When building another image from the [ARM64 workflow](.github/workflows/xfce.yml), update all three together. A fresh build from a changing Debian mirror will have a different digest.

On development branches, `[xfce-image]` builds a new image. A subsequent push with `[xfce-check]` exercises that branch's latest image under the ARM64 Android runtime on Linux. If the artifact has expired or the commit also includes `[xfce-release]`, the test downloads the image through the installer using the descriptor inside the published APK. `[xfce-test]` runs an Android 16 x86_64 emulator with a separate Debian image built from the same package list. The emulator downloads its image through a local test server that deliberately breaks the first response. It tests the install button, resume, extraction, Xfce startup, Firefox, NetSurf, Thunar, Terminal, LibreOffice, backgrounding and 20 launches. Both jobs collect screenshots for review.

## Installing the Labwc edition

Use an ARM64 device running Android 10 or later. For a side-by-side test, install **PocketLinux Test** (`com.pocketlinux.app.test`). It has a separate data directory. Uninstalling an app deletes its private Debian files.

1. Open the app and tap **Скачать Debian 13**. The app checks the suite, architecture, filename, size and SHA-256 from the [release manifest](https://github.com/GHDD02/PocketLinux/releases/latest/download/manifest.json).
2. For manual installation, choose the PocketLinux `debian13-arm64-labwc.tar.zst` archive with **Выбрать архив**. The installer expects the ARM64 shell, dynamic loader and `/usr/local/bin/pocketlinux-session`. Only use trusted archives.
3. Save your work and back up important data before reinstalling. The desktop stops when you confirm. Reinstallation keeps `/root` and all of `/home`. Packages and files elsewhere, including `/etc`, are replaced. When names conflict, the previous file keeps its path and the new default gets a `.plx-dist` suffix, numbered if needed.
4. If an upgrade is interrupted, restart the app to resume it. Keep both `rootfs` and `rootfs.old` until recovery finishes. The app only cleans up `rootfs.retired` after migration succeeds.

Desktop sessions use `HOME=/root`. With Android storage permission, Debian programs can access shared files at `/mnt/phone`. See [SECURITY.md](SECURITY.md) before enabling this.

## Using the Labwc edition

Install a matching signed APK over PocketLinux Test to keep the current Debian image and files. The app supplies a Labwc desktop profile in `/run/pocket/desktop`. The app uses Russian panel labels for Russian Android app locales and English otherwise. Debian applications may have their own language settings.

- **Apps** searches installed programs with Fuzzel. Tap the wallpaper to dismiss the list. **Files** opens PCManFM in `/root`. **Terminal** opens Bash in Foot.
- **Web** prefers an installed Firefox ESR or Firefox, then NetSurf. The published v0.4.0 filesystem has no browser. On that image, type `y` and press Enter in the installation window to refresh APT and install NetSurf, or decline to leave the system unchanged. NetSurf is suitable for simple pages and has limited JavaScript support. The new image recipe includes NetSurf.
- The display setting changes the logical size of the whole desktop, including the input coordinates. At 200%, a 2340 × 1080 phone uses a 1170 × 540 desktop. Small screens limit zoom to leave room for windows. Set 100% for native resolution.
- Put a custom PNG at `~/.config/pocketlinux/wallpaper.png` and restart the session to change the background. Existing Labwc autostart and Waybar user configuration take precedence. If the desktop fails to appear, the startup dialog can restart into a separate Bash session. Restarting closes open applications.

## Runtime and verification

- `libpocketlinux.so` loads ELF64 binaries and scripts. It translates selected system calls through seccomp and SIGSYS, maps guest paths, and implements fakeroot metadata and SysV shared memory. The standalone command uses a minimal Debian environment. The display host clears its environment, sets session variables and passes `--inherit-env`.
- Android may deny hard links in app storage. When that happens, `dpkg` can still save backups of regular files in the private Debian filesystem. The runtime writes and syncs a copy before publishing it under the backup name. Other hard links can still fail, including packages that require linked files in their payload.
- File creation respects the guest umask. Debian tools can copy extended attributes without overwriting PocketLinux ownership metadata. Programs launched through the same desktop host share a SysV shared memory table. Independent console launches have separate tables.
- `libpocketlinux_host.so` connects Labwc to Android using a Wayland bridge and a shared framebuffer. Labwc uses the Pixman CPU renderer. Each desktop gets a private Xauthority cookie for local Xwayland clients. The ALSA plugin transfers audio to the Android AAudio daemon.
- **Experimental Vulkan** supports a subset of ICD operations. The probe and triangle test do not establish full Mesa Zink support. Running arbitrary OpenGL applications through Zink still needs additional Vulkan commands and device tests.
- The [ARM64 workflow](.github/workflows/test-debian.yml) uses Linux and the v0.4.0 image to check installer recovery, Debian packages, Labwc, Foot and Xwayland. The online mirror test runs on development pushes and manual runs. Android display, audio and GPU endpoints have test doubles. The optional Android 16 x86_64 emulator job runs the test APK, taps panel buttons, checks Bash job control, installs NetSurf through APT and verifies the Debian website on screen. It also checks package state and a Debian HTTPS download across rapid restarts. Physical ARM64 phones, cellular handover, private DNS and hardware acceleration require separate tests.
- The ELF layout check examines loadable segments against 16 KiB boundaries. It does not execute programs on a 16 KiB kernel.

## Build and test

Use Linux x86_64 or ARM64, a JDK 21, CMake, Ninja, GCC/G++, Python 3, `zip`, `zlib1g-dev`, `libwayland-dev`, `libxkbcommon-dev`, `libasound2-dev` and `zstd`. Android builds use SDK platform 36, Build-Tools 35.0.0 and NDK 29.0.14206865. Set `ANDROID_HOME` and `ANDROID_NDK_HOME`. APK builds also require `curl` and `dpkg-deb`. The first build fetches a SHA-256 pinned Debian package for the wallpaper client and caches it under `build/cache` or `$XDG_CACHE_HOME`. The build uses `~/.android/debug.keystore` by default.

```bash
./scripts/test_app.sh
./scripts/test_stage1.sh
./scripts/test_stage2.sh
./scripts/test_stage3.sh
./scripts/test_stage4.sh

# Use a trusted Debian 13 archive matching the Linux host CPU.
./scripts/test_debian13.sh "$ARCHIVE" "$SHA256"
# With the PocketLinux desktop image, also exercise the mirror and desktop.
./scripts/test_debian13.sh "$ARCHIVE" "$SHA256" --online --desktop

# Side-by-side debug APK, saved as build-apk/PocketLinux.apk.
POCKETLINUX_APP_ID=com.pocketlinux.app.test ./scripts/build_apk.sh
# With an authorized ARM64 Android device connected, install and probe the APK.
./scripts/test_adb_stage1.sh
```

The Debian test extracts into a temporary directory. By default it uses empty APT sources and a local package. It checks installation, upgrade, removal, purge, package scripts, edited configuration files and package consistency.

- `--online` uses a temporary HTTPS source for Debian Trixie and the Debian archive keyring. It updates the index, installs and runs `hello`, then purges it. It installs Git, Python 3, build-essential and NetSurf. Fresh runtime processes build and run a C program and read its Git commit. It copies host DNS settings into the test image and supplies a CA bundle if missing. Set `PLX_TEST_HTTPS_PROXY` if needed. The v0.4.0 archive retains its original HTTP source. The rootfs builder now defaults to HTTPS.
- `--desktop` runs the image's session script with a test autostart file. It checks the size reported by Labwc before and after a landscape-to-portrait resize, looks for Foot's background pixels in the shared framebuffer, sends text and Enter through the Link protocol and queries Xwayland's keyboard map. This test needs a native PocketLinux image with Labwc, Foot, Xwayland, `wlr-randr` and `xkbcomp`.

To build the ARM64 filesystem with `mmdebstrap` and Zstandard, see [the rootfs workflow](.github/workflows/build-rootfs.yml) and [the build script](scripts/make_debian_rootfs.sh).

## License & Attribution

Licensed under **GNU GPL v3.0** — see [LICENSE](LICENSE) and [NOTICE](NOTICE).

- Forked from [everettjf/PocketNT v0.2.5](https://github.com/everettjf/PocketNT/releases/tag/v0.2.5) (GPL-3.0).
- Vendors single-file Zstandard decoder (`setup/third_party/zstddeclib.c`) from [facebook/zstd v1.5.7](https://github.com/facebook/zstd) (BSD-3-Clause / GPL-2.0).
- Android launcher icon robot attribution: CC BY 3.0.
- Both editions include the Debian Trixie build of [swaybg](https://github.com/swaywm/swaybg). Its copyright and license text are packaged at `assets/desktop/swaybg-copyright` or `assets/xfce/swaybg-copyright`. The Labwc background is [Horizon](artwork/horizon.svg).
