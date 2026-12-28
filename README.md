# PocketLinux

PocketLinux runs an ARM64 Debian 13 (Trixie) userspace on the Android Linux kernel. The project adapts the Android interface and device bridges from [PocketNT v0.2.5](https://github.com/everettjf/PocketNT/releases/tag/v0.2.5). No Android root access is required.

This development branch starts from [PocketLinux v0.4.0](https://github.com/GHDD02/PocketLinux/releases/tag/v0.4.0). Changes here apply to builds from this branch. Existing release APKs retain their original installer and update behavior.

## Install on Android

Use an ARM64 device running Android 10 or later. For a side-by-side test, install **PocketLinux Test** (`com.pocketlinux.app.test`). It has a separate data directory. Uninstalling an app deletes its private Debian files.

1. Open the app and tap **Скачать Debian 13**. The app checks the suite, architecture, filename, size and SHA-256 from the [release manifest](https://github.com/GHDD02/PocketLinux/releases/latest/download/manifest.json).
2. For manual installation, choose the PocketLinux `debian13-arm64-labwc.tar.zst` archive with **Выбрать архив**. The installer expects the ARM64 shell, dynamic loader and `/usr/local/bin/pocketlinux-session`. Only use trusted archives.
3. Save your work and back up important data before reinstalling. The desktop stops when you confirm. Reinstallation keeps `/root` and all of `/home`. Packages and files elsewhere, including `/etc`, are replaced. When names conflict, the previous file keeps its path and the new default gets a `.plx-dist` suffix, numbered if needed.
4. If an upgrade is interrupted, restart the app to resume it. Keep both `rootfs` and `rootfs.old` until recovery finishes. The app only cleans up `rootfs.retired` after migration succeeds.

Desktop sessions use `HOME=/root`. With Android storage permission, Debian programs can access shared files at `/mnt/phone`. See [SECURITY.md](SECURITY.md) before enabling this.

## Runtime and verification

- `libpocketlinux.so` loads ELF64 binaries and scripts. It translates selected system calls through seccomp and SIGSYS, maps guest paths, and implements fakeroot metadata and SysV shared memory. The standalone command uses a minimal Debian environment. The display host clears its environment, sets session variables and passes `--inherit-env`.
- File creation respects the guest umask. Debian tools can copy extended attributes without overwriting PocketLinux ownership metadata. Programs launched through the same desktop host share a SysV shared memory table. Independent console launches have separate tables.
- `libpocketlinux_host.so` connects Labwc to Android using a Wayland bridge and a shared framebuffer. Labwc uses the Pixman CPU renderer. Each desktop gets a private Xauthority cookie for local Xwayland clients. The ALSA plugin transfers audio to the Android AAudio daemon.
- **Experimental Vulkan** supports a subset of ICD operations. The probe and triangle test do not establish full Mesa Zink support. Running arbitrary OpenGL applications through Zink still needs additional Vulkan commands and device tests.
- The [ARM64 workflow](.github/workflows/test-debian.yml) uses Linux and the v0.4.0 image to check installer recovery, Debian packages, Labwc, Foot and Xwayland. The online mirror test runs on development pushes and manual runs. Android display, audio and GPU endpoints have test doubles. Android startup, 16 KiB devices, touch input and hardware acceleration require separate device tests.
- The ELF layout check examines loadable segments against 16 KiB boundaries. It does not execute programs on a 16 KiB kernel.

## Build and test

Use Linux x86_64 or ARM64, a JDK 21, CMake, Ninja, GCC/G++, Python 3, `zip`, `zlib1g-dev`, `libwayland-dev`, `libxkbcommon-dev`, `libasound2-dev` and `zstd`. Android builds use SDK platform 36, Build-Tools 35.0.0 and NDK 29.0.14206865. Set `ANDROID_HOME` and `ANDROID_NDK_HOME`. The build uses `~/.android/debug.keystore` by default.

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

- `--online` uses a temporary HTTPS source for Debian Trixie and the Debian archive keyring. It updates the index, installs and runs `hello`, then purges it. It copies host DNS settings into the test image and supplies a CA bundle if missing. Set `PLX_TEST_HTTPS_PROXY` if needed. The v0.4.0 archive retains its original HTTP source. The rootfs builder now defaults to HTTPS.
- `--desktop` runs the image's session script with a test autostart file. It checks the size reported by Labwc before and after a landscape-to-portrait resize, looks for Foot's background pixels in the shared framebuffer, sends text and Enter through the Link protocol and queries Xwayland's keyboard map. This test needs a native PocketLinux image with Labwc, Foot, Xwayland, `wlr-randr` and `xkbcomp`.

To build the ARM64 filesystem with `mmdebstrap` and Zstandard, see [the rootfs workflow](.github/workflows/build-rootfs.yml) and [the build script](scripts/make_debian_rootfs.sh).

## License & Attribution

Licensed under **GNU GPL v3.0** — see [LICENSE](LICENSE) and [NOTICE](NOTICE).

- Forked from [everettjf/PocketNT v0.2.5](https://github.com/everettjf/PocketNT/releases/tag/v0.2.5) (GPL-3.0).
- Vendors single-file Zstandard decoder (`setup/third_party/zstddeclib.c`) from [facebook/zstd v1.5.7](https://github.com/facebook/zstd) (BSD-3-Clause / GPL-2.0).
- Android launcher icon robot attribution: CC BY 3.0.
