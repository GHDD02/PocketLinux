# PocketLinux

PocketLinux runs an ARM64 Debian 13 (Trixie) userspace on the Android Linux kernel. The project adapts the Android interface and device bridges from [PocketNT v0.2.5](https://github.com/everettjf/PocketNT/releases/tag/v0.2.5). No Android root access is required.

[Русская версия](README.md) · [Release history](https://github.com/GHDD02/PocketLinux/releases) · [Security](SECURITY.md)

## KDE Plasma on Debian 13

**Current Plasma preview** · [RC6 Lab APK for Android ARM64](https://github.com/GHDD02/PocketLinux/releases/download/plasma-0.6.0-rc6-lab/PocketLinux-Plasma-arm64.apk) · [Desktop 0.1 for Linux x86_64](https://github.com/GHDD02/PocketLinux/releases/download/plasma-0.6.0-rc6-lab/PocketLinux-Desktop-linux-x86_64.tar.gz) · [Release notes](https://github.com/GHDD02/PocketLinux/releases/tag/plasma-0.6.0-rc6-lab)

RC6 Lab shares the running Plasma session with a fullscreen Rust/SDL2 client. On Debian 12/13 install `libsdl2-2.0-0 libusb-1.0-0 adb`, extract the archive and open its directory. Enable USB debugging only for your own trusted laptop and authorize it with `adb devices`. Keep PocketLinux open, choose **Linux laptop → ADB**, then run `./pocketlinux-desktop --adb` within 90 seconds. Disable debugging after use. For an extended second display, add `--display 1`. The client requests up to 1920×1200 at connection time.

**Ctrl+Alt+G** releases input and returns to a window. Click the image to capture input again. **Ctrl+Alt+Enter** toggles fullscreen, **Ctrl+Alt+M** minimizes and **Ctrl+Alt+D** disconnects. KDE and the open applications remain on the phone. The [emulator test](https://github.com/GHDD02/PocketLinux/actions/runs/53297884971) uses ADB and X11. The USB accessory path without debugging is experimental and needs a physical phone. Wayland may reserve system shortcuts. Audio, clipboard and file transfer are outside this first preview. See the [client source](clients/linux) and [ARM64 verification](https://github.com/GHDD02/PocketLinux/actions/runs/53298245647).

RC5 Lab adds optional per-application VirGL and local playback via Android. [RC4](https://github.com/GHDD02/PocketLinux/releases/tag/plasma-0.6.0-rc4) is the previous Plasma preview without those experiments. The GitHub Latest label still belongs to the separate [Labwc v0.4.0 release](https://github.com/GHDD02/PocketLinux/releases/tag/v0.4.0).

Use an ARM64 phone with Android 10 or later and 6 GB free in internal storage. Install **PocketLinux Plasma**, open it and tap **Установить Debian 13**. The first run downloads a 1.18 GB archive, verifies its size and SHA-256, extracts the system and opens Plasma. Downloads can resume after a connection loss. Later launches use the existing installation. This preview uses a test certificate and its own app ID `com.pocketlinux.app.plasma`. It can coexist with Xfce. Uninstalling it removes its Debian files.

To upgrade from Plasma RC1 through RC5, save your work and install RC6 Lab over the existing app. Android keeps the same private data directory. These builds pin the [same image and package list](https://github.com/GHDD02/PocketLinux/releases/tag/plasma-0.6.0-rc1). Uninstalling first deletes your home directory.

In the side menu, **Display** controls native resolution, OpenGL ES 3 presentation and the automatic keyboard. Native resolution and keyboard defaults are on. The app enables OpenGL ES on compatible devices and chooses bitmap output for known software drivers such as SwiftShader. On a 2340×1080 display at 200%, KWin renders a 2340×1080 frame with a 1170×540 logical layout. The display panel shows the active renderer, framebuffer dimensions and Android view dimensions. For a 1:1 image, leave native resolution on, use the screen aspect ratio and reset any pinch zoom. The app can render up to 4096 pixels per side. Android determines the available window size. On slower devices you can disable native resolution and restart Debian for a smaller framebuffer. Choose the display scale in the Android panel so that touch input and KWin use the same coordinates.

Tapping an editable field in a Wayland application can open Android’s keyboard. Connecting an external keyboard suppresses automatic opening. For applications that do not report text focus, use **Keyboard** in the side menu. The [input method](desktop/plasma/defaults/input.py) receives focus through KWin and discards surrounding text. The app transmits committed text through a private socket.

PocketLinux assembles the image from [Debian's signed repositories](desktop/plasma/sources.list). The [package list](desktop/plasma/packages) includes Plasma 6.3.6 from Trixie, KWin, Dolphin, Konsole, Kate, Firefox ESR, LibreOffice, Gwenview, Okular, Git, Python and build tools. Use `apt update` before installing more packages.

KWin runs as a Wayland client of the Android display bridge. The [session](desktop/plasma/defaults/session) starts the Plasma shell and KDE services on a private D-Bus session. On first start a [Plasma script](desktop/plasma/defaults/layout.js) sets up the top bar and floating task manager with eight pinned applications. Use Plasma's edit mode to customize the panels. The [Solstice wallpaper](artwork/solstice.svg) is included in the APK. Subsequent launches keep your settings.

KWin renders the desktop in software. Android presents the completed image through OpenGL ES 3 on supported devices. Debian shares the phone's kernel. Xwayland is disabled in this session because Android rejected its socket operations in testing. Applications must support Wayland. Features requiring a system login manager, systemd as PID 1 or direct control of hardware are limited. Debian root is local to the app. Read the [browser and file access limitations](SECURITY.md) before use.

For the base Plasma configuration, build with `POCKETLINUX_APP_ID=com.pocketlinux.app.plasma ./scripts/build_apk.sh` after configuring the Android SDK, NDK and signing keystore. To recreate the wallpaper, run `inkscape artwork/solstice.svg --export-filename=desktop/plasma/defaults/solstice.png`.

On a development branch, push with `[plasma-image]` to build an ARM64 image. Use `[plasma-check]` on a subsequent push to check the latest image for the branch. Adding `[plasma-release]` selects the public APK and checks its pinned image through the real Java downloader. Use `[plasma-test]` for the one-tap Android 16 emulator test. Add `[plasma-upgrade]` to install RC1 first and upgrade with the image server stopped. For a comparison with RC3, combine `[plasma-test]` and `[plasma-compare]` instead of the RC1 upgrade. For the pixel grid and display benchmark alone, combine `[plasma-test]` with `[plasma-display]`. Use `[plasma-profile]` with `[plasma-test]` for a single build. Add `[plasma-soak]` to `[plasma-check]` for 36 background and restore cycles with a live terminal. Add `[plasma-fractional]` to `[plasma-check]` to exercise the ARM64 compositor at 175%. The emulator uses a disposable x86_64 Debian build with the same package list. The ARM64 job runs the Android runtime on Linux. Neither measures performance on a physical phone.

### RC5 Lab graphics and video

[Download RC5 Lab for Android ARM64](https://github.com/GHDD02/PocketLinux/releases/tag/plasma-0.6.0-rc5-lab). The experimental ARM64 build shares RC4's Debian image and test signing certificate. Save your data before upgrading. Android can block a downgrade, and uninstalling removes the Debian home directory.

Open **Display → Test GPU and video**. The report lists Android's Vulkan device, the result of a Debian shader test, and the Android decoder used for each of four eight-frame 720p clips. The decoder test reads luma from the center of each frame. A driver that allows only Surface output may fail this check. For a local file under `/root` or the mounted phone storage, use Dolphin's **Play using Android** action. Android chooses the playback decoder independently. Press Back to return to KDE. Firefox video decoding is unchanged.

Run `pocket-gpu --check` in Konsole for details. To opt in for a single Wayland application, use `pocket-gpu PROGRAM [ARG ...]`. Mesa's virpipe backend forwards GL commands over a private socket to virglrenderer running on Android OpenGL ES. The launcher checks 131,072 pixels across two patterns before starting the application. A timeout, incorrect pixels or a recognized software renderer leaves the original application environment in place. The launcher never restarts a program after it has started. A passing test does not guarantee compatibility or higher throughput for a particular program.

- **KDE** uses QPainter. [KWin 6.3.6](https://invent.kde.org/plasma/kwin/-/blob/v6.3.6/src/backends/wayland/wayland_backend.cpp#L550) requires both linux-dmabuf and a DRM device to offer nested OpenGL compositing. Our [Wayland server](display/wl_server.cpp) exposes shared-memory buffers. Android can still present the final frame with OpenGL ES.
- **Vulkan** works for a native Android triangle. The [Pocket ICD check](tests/gpu/icd_coverage.py) found 40 of 137 Vulkan 1.0 entry points, with core functions such as `vkCmdDraw` and `vkQueueSubmit` missing. [Zink](https://docs.mesa3d.org/drivers/zink.html) needs a working guest Vulkan implementation. Local Zink over CPU Vulkan passed the shader test. The [Venus](https://docs.mesa3d.org/drivers/venus.html) experiment failed buffer export. Neither path is enabled for users.
- **Android 16 AVD** ran [two correct VirGL shader tests on ANGLE](https://github.com/GHDD02/PocketLinux/actions/runs/52803011569). On this software GPU, 100 small draws took 70.5 and 75.7 ms through VirGL compared with 18.4 ms on llvmpipe. The [legacy emulator renderer](https://github.com/GHDD02/PocketLinux/actions/runs/52802786277) returned black pixels without reporting a GL error. The four codec probes decoded 32 of 32 frames. These measurements describe the emulator only.

The [Wayland test](https://github.com/GHDD02/PocketLinux/actions/runs/52807265625) checks a [visible es2gears window](docs/plasma/rc5/virgl.png) in KDE. KWin offered XR30, which [reversed the red and blue gears](https://github.com/GHDD02/PocketLinux/actions/runs/52807052809) on the GLES bridge. The launcher limits only the opted-in application to 8 bits per channel. Three screenshots per renderer confirmed the correct colors and animation. In this instrumented run es2gears reported 11.2–12.5 FPS on forced virpipe and 50.3–55.6 FPS on llvmpipe. The emulator bypasses the software guard only for this test.

[Android settings](https://github.com/GHDD02/PocketLinux/actions/runs/52804979628) and [full Android playback and desktop tests](https://github.com/GHDD02/PocketLinux/actions/runs/52804564027) covered the Russian controls, video and return to KDE, [live Firefox searches](docs/plasma/rc5/firefox.png), LibreOffice and 20 launches. The [signed ARM64 check](https://github.com/GHDD02/PocketLinux/actions/runs/52807426385) verified the final package, downloaded the image and ran the extracted runtime on ARM64 Linux.

For this build use `PLX_GRAPHICS_LAB=true POCKETLINUX_APP_ID=com.pocketlinux.app.plasma ./scripts/build_apk.sh`. Install Meson 1.7.2, Ninja, pkg-config and patch in addition to the SDK, NDK and normal build tools. [The build script](scripts/build_virgl.sh) verifies the Debian source archives for libepoxy and virglrenderer. For emulator testing, combine `[plasma-test]` with `[plasma-lab] [plasma-video]` for playback and the full desktop suite. Select `[plasma-gpu] [plasma-angle]` for isolated codecs and drawing. The separate `[plasma-lab] [plasma-angle]` runs with `[plasma-gears]` or `[plasma-settings]` exercise a visible Wayland application or the Android settings dialog.

### RC4 display

[ScreenGl](app/src/com/pocketlinux/app/ScreenGl.java) uploads changed rectangles from shared memory to one OpenGL ES texture. At native size the shader reads individual texels without interpolation. [DesktopSurface](app/src/com/pocketlinux/app/DesktopSurface.java) runs swaps on a separate thread. It merges pending updates when frames arrive during a swap and refreshes the entire texture if the queue fills. The cursor and touch controls use the same destination rectangle as the desktop.

If EGL setup or a draw fails, the app returns to the bitmap path with a fresh copy of the desktop. On an emulator, the [comparison](https://github.com/GHDD02/PocketLinux/actions/runs/52750099468) sent 300 updates per pass. SurfaceFlinger recorded 112 and 137 frames for SwiftShader via OpenGL ES, and 283 and 284 frames for the bitmap path. This result motivated the automatic software-driver fallback. To switch manually, use **Display → GPU display via OpenGL ES 3**. The change applies without restarting Debian. Enabling this setting does not enable Vulkan, Zink or GPU rendering inside Firefox and KWin. The Android emulator uses SwiftShader and cannot measure a phone GPU.

The [display test](tests/plasma/display.py) compares a one-pixel grid against Android screenshots at 2340×1080. The [RC4 run](https://github.com/GHDD02/PocketLinux/actions/runs/52752394777) matched all 2,527,200 pixels on initial display, after a partial update, in bitmap mode, in automatic mode, after re-enabling OpenGL ES and after returning from the background. Off-screen OpenGL ES readbacks matched at 2340×1080, 1281×719, 1080×2400 and 3200×1440, including changes to single pixels. The test activity is only compiled into the dedicated x86_64 display test package.

The [forced OpenGL ES run](https://github.com/GHDD02/PocketLinux/actions/runs/52749183410) exercised [Dolphin](docs/plasma/rc4/gles-files.png) and [Firefox](docs/plasma/rc4/gles-firefox.png) with Plasma at 2340×1080. The Dolphin window (x=410…1929, y=130…901) was pixel-identical to the RC3 emulator screenshot at the same resolution. During continuous terminal updates the median CPU load across three samples rose from 76.7% in RC3 to 127.9% with forced software OpenGL ES, where 100% is one CPU core.

In the [RC4 automatic mode test](https://github.com/GHDD02/PocketLinux/actions/runs/52750930802/job/163267405325), the same emulator ran RC3 and RC4 in sequence. RC4 detected SwiftShader and used the bitmap path. Median terminal CPU across three samples was 79.3% in RC3 and 79.1% in RC4. Median start time across five starts was 6.00 s and 5.46 s respectively. These are measurements from a single AVD run. The test also verified an offline RC3 upgrade, the [live terminal after resume](docs/plasma/rc4/automatic-resumed.png), [LibreOffice](docs/plasma/rc4/automatic-office.png), two websites, four searches in Firefox and 20 cold starts.

### RC3 performance and stability

The display service now handles Android's hidden-window signal. While the window is hidden it keeps the newest pixels, releases Wayland buffers and paces frame callbacks to at most four per second. It sends one full snapshot on return at the same resolution. Android can still stop background processes. Save open documents before closing or upgrading the app.

On a visible desktop, the service sends all changed rectangles for one commit together and skips copying unchanged large scanlines. The display resolution and KDE software renderer are unchanged. Plasma startup now waits for KWin and Plasma on D-Bus, checks for a usable desktop and leaves a customized layout alone. Both services get up to 90 seconds to respond. Crash reporting only reads the last 8 KiB of the session log.

[Android 16 comparison](https://github.com/GHDD02/PocketLinux/actions/runs/52709784810) on one x86_64 Pixel 6 emulator at 2340×1080 with two virtual CPUs, 4 GB RAM and SwiftShader. The [test](tests/plasma/profile.py) installs RC2 first and upgrades to RC3 with the Debian download server stopped.

| Measurement | RC2 | RC3 |
| --- | ---: | ---: |
| Five cold starts, median time to the Plasma probe | 6.585 s | 5.372 s |
| Idle CPU, 8 s | 0.6% | 0.9% |
| CPU during terminal scrolling | 75.7% | 78.8% |
| CPU with the terminal hidden, 12 s | 31.1% | 15.4% |
| Android frame time during scrolling, p50 | 48 ms | 44 ms |
| Android frame time during scrolling, p95 | 89 ms | 73 ms |
| Android frames flagged as janky | 85.6% | 87.7% |

CPU usage is relative to one core and covers processes present at both sample boundaries. Active results are medians of three ten-second runs, including the median of each Android percentile. The startup probe checks the panels and desktop entries and polls once per second. These are short sequential measurements. Active CPU and the fraction of delayed frames increased. Full PSS was unavailable for one process in each sample. The emulator cannot establish battery life, thermal behavior or physical phone performance.

The emulator checked the saved file after upgrading and the visible terminal counter against the guest's output after returning. It completed a 20-start series, opened LibreOffice and checked two websites and four searches in Firefox. [After returning](docs/plasma/rc3/rc3-resumed.png) · [Firefox results](docs/plasma/rc3/search-web.png) · [Writer](docs/plasma/rc3/office.png)

On ARM64 at 200%, [RC2](https://github.com/GHDD02/PocketLinux/actions/runs/52705453382) sent 731 display messages in six seconds of terminal scrolling. [RC3](https://github.com/GHDD02/PocketLinux/actions/runs/52709977610) sent 181. The changed regions sent in five hidden seconds fell from 604 to zero. The [175% test](tests/plasma/soak.py) completed [36 restores and 737 consecutive disk checkpoints](https://github.com/GHDD02/PocketLinux/actions/runs/52709784810) in 370 seconds. The display host alone held 18,516 KiB RSS and 19 file descriptors at all six samples. [First restore](docs/plasma/rc3/soak-1.png) · [Last restore](docs/plasma/rc3/soak-36.png)

### RC2 checks

Dolphin's menu on Android 16 at the same UI scale. Both crops show 722×67 pixels at (53, 0) on a 2340×1080 display.

[RC1 full frame](docs/plasma/android16/files.png)

![RC1 menu](docs/plasma/rc2/menu-rc1.png)

[RC2 full frame](docs/plasma/rc2/files.png)

![RC2 menu](docs/plasma/rc2/menu-rc2.png)

[Russian Gboard in Firefox](docs/plasma/rc2/keyboard.png) · [After dismissal](docs/plasma/rc2/dismissed.png) · [After Ctrl+L and Enter](docs/plasma/rc2/after-enter.png) · [Search results](docs/plasma/rc2/search.png) · [LibreOffice](docs/plasma/rc2/office.png) · [ARM64 text input at 175%](docs/plasma/rc2/typing-175.png) · [Android 16 upgrade and restarts](https://github.com/GHDD02/PocketLinux/actions/runs/52702074007) · [Signed ARM64 runtime at 200%](https://github.com/GHDD02/PocketLinux/actions/runs/52702232775)

On the Android 16 AVD, Gboard took 4.9–5.3 seconds to appear. The first readback after an in-place upgrade returned «ривет». A second attempt and a clean install both returned «привет». The missing letter could be an OCR or input error. The test now retains failed screenshots.

The [Firefox check](tests/plasma/live_browser.py) opens the Debian and KDE websites, enters queries through real search forms and reads the content of matching results on at least two domains. A challenge page or an echoed search term does not count. The [Android test](tests/plasma/android_browser.py) types live URLs in Firefox. If the expected page does not appear, it opens the same URL in a new tab. It checks the page body below the address bar using OCR. On the Russian Android 16 AVD, it taps the six Gboard keys for «привет», checks the word in the address bar, then verifies that the IME has closed. For RC1, see the [Android 16 screenshots](docs/plasma/android16) and the [20-start test run](https://github.com/GHDD02/PocketLinux/actions/runs/52651707622). Firefox automation is confined to the disposable test environment. The installed APK has no browser automation or local test page.

[RC1 ARM64 test screenshots](docs/plasma/arm64) show the [desktop](docs/plasma/arm64/desktop.png), [Dolphin](docs/plasma/arm64/files.png), [DuckDuckGo](docs/plasma/arm64/search-web.png), [Yahoo](docs/plasma/arm64/search-yahoo.png) and the [Python article opened from the search results](docs/plasma/arm64/article-pathlib.png). The striped address bar is Firefox's indicator that the test controls the browser.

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
- The Xfce and Labwc editions include the Debian Trixie build of [swaybg](https://github.com/swaywm/swaybg). Its copyright and license text are packaged at `assets/desktop/swaybg-copyright` or `assets/xfce/swaybg-copyright`. The Labwc background is [Horizon](artwork/horizon.svg).

## Releases

- [Plasma 0.6.0 RC6 Lab · Current Plasma preview](https://github.com/GHDD02/PocketLinux/releases/tag/plasma-0.6.0-rc6-lab) · [APK](https://github.com/GHDD02/PocketLinux/releases/download/plasma-0.6.0-rc6-lab/PocketLinux-Plasma-arm64.apk) · [Linux desktop](https://github.com/GHDD02/PocketLinux/releases/download/plasma-0.6.0-rc6-lab/PocketLinux-Desktop-linux-x86_64.tar.gz) · [SHA-256](https://github.com/GHDD02/PocketLinux/releases/download/plasma-0.6.0-rc6-lab/SHA256SUMS)
- [Plasma 0.6.0 RC5 Lab](https://github.com/GHDD02/PocketLinux/releases/tag/plasma-0.6.0-rc5-lab) · [APK](https://github.com/GHDD02/PocketLinux/releases/download/plasma-0.6.0-rc5-lab/PocketLinux-Plasma-arm64.apk) · [SHA-256](https://github.com/GHDD02/PocketLinux/releases/download/plasma-0.6.0-rc5-lab/PocketLinux-Plasma-arm64.apk.sha256)
- [Plasma RC4](https://github.com/GHDD02/PocketLinux/releases/tag/plasma-0.6.0-rc4) · [Xfce RC2](https://github.com/GHDD02/PocketLinux/releases/tag/xfce-0.5.0-rc2) · [Labwc v0.4.0](https://github.com/GHDD02/PocketLinux/releases/tag/v0.4.0) · [All releases](https://github.com/GHDD02/PocketLinux/releases)
