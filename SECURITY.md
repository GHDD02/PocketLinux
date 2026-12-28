# Security

## Trust model

Debian programs share the Android permissions of PocketLinux. The Android app sandbox is the security boundary. The guest root account emulates user and file metadata inside the app. It grants no Android root privileges. Treat programs and archives as trusted code. Do not rely on the guest filesystem or fake user IDs to isolate mutually untrusted applications.

Granting all-files access makes shared phone files available to guest programs through `/mnt/phone`. These programs can change or delete files there. Keep separate backups before reinstalling the system or testing software.

The installer compares automatic downloads with SHA-256 checksums from the same GitHub release. This detects damaged downloads. A checksum on the same server does not independently authenticate the publisher. Android also checks the signing identity when replacing an installed APK. Use the separate test package with disposable data for development.

## Reporting

Check the [PocketLinux security page](https://github.com/GHDD02/PocketLinux/security) for private reporting options. If private reporting is unavailable, ask the maintainer for a private channel without disclosing sensitive details. Review logs before sharing them and remove personal data, tokens, file names and private URLs.
