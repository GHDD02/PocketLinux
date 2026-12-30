# Security

## Trust model

Debian programs share the Android permissions of PocketLinux. The Android app sandbox is the security boundary. The guest root account emulates user and file metadata inside the app. It grants no Android root privileges. Treat programs and archives as trusted code. Do not rely on the guest filesystem or fake user IDs to isolate mutually untrusted applications.

Granting all-files access makes shared phone files available to guest programs through `/mnt/phone`. These programs can change or delete files there. Keep separate backups before reinstalling the system or testing software.

The Xfce and Plasma installers verify each image against the size and SHA-256 pinned inside the signed APK. The Labwc installer compares automatic downloads with SHA-256 checksums from the same GitHub release. This detects damaged downloads. A checksum on the same server does not independently authenticate the publisher. Android also checks the signing identity when replacing an installed APK. Use the separate test package with disposable data for development.

## Browsers in the Debian desktop

PocketLinux uses the Android app sandbox. Linux namespace creation can be denied, and the runtime cannot install additional guest seccomp filters. Firefox may therefore lack some process isolation that it has on a regular Debian PC. A working browser test verifies rendering and connectivity only. Keep the Debian packages up to date, leave shared phone access off unless needed and use an updated Android browser for sensitive accounts.

## Reporting

Check the [PocketLinux security page](https://github.com/GHDD02/PocketLinux/security) for private reporting options. If private reporting is unavailable, ask the maintainer for a private channel without disclosing sensitive details. Review logs before sharing them and remove personal data, tokens, file names and private URLs.
