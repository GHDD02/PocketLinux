# Contributing to PocketLinux

Report reproducible problems in [PocketLinux issues](https://github.com/GHDD02/PocketLinux/issues/new). Include the app version, device model, Android version, page size and the command or action that failed. Review logs for personal information before attaching them. For sensitive reports see [SECURITY.md](SECURITY.md).

## The clean room

Keep the clean-room provenance of inherited PocketNT components. Contributions may be based on:

- public documentation, public headers and the structure layouts in public symbols;
- what programs ask for at run time, seen from the outside: system calls, their arguments and results.

They may not be based on leaked source code, on decompiled Microsoft code, or on code of other projects whose license does not
allow it. If you have seen Windows source code, please do not work on the parts it covers.

Never commit files of Windows or of other people's programs, not even for a test.

## What fits

PocketLinux targets Debian 13 ARM64 on Android. Keep compatibility with the shared PocketNT protocols where the Android interface, Vulkan and sound components still use them. Preserve third-party license notices.

Use English for code comments and project documentation. Add Android strings in the default and Simplified Chinese resources. Keep existing translations in sync when possible and mention language fallbacks in the pull request.

## Building and testing

Follow the [build instructions](README.en.md#build-and-test). Include a regression test when possible. Distinguish Linux host results, Android device results and checks performed using test doubles. The ARM64 workflow uses the published Debian image for package and desktop tests. Development pushes and manual runs also exercise the Debian HTTPS mirror. The APK build workflow runs the host suites and packages the Android binaries.

By contributing you agree that your work is under the project's license, [GPL-3.0](LICENSE).

## Being together

Be kind and to the point. Criticize code, not people. Harassment is not tolerated; the maintainer removes it, and those who
keep at it.
