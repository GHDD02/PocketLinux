#!/usr/bin/env bash
# Exercise the packaged shell logic without editing a real KDE home directory.
set -euo pipefail
base="$(cd "$(dirname "$0")/../.." && pwd)"
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT
cd "$tmp"
export HOME="$tmp" PATH="$tmp:$PATH"
mkdir .config
sed 's|^cd /run/pocket/plasma$|cd "$HOME"|' "$base/desktop/plasma/defaults/check-session" > check
cat > gdbus <<'MOCK'
#!/bin/sh
set -eu
if [ "$1" = wait ]; then
    [ "$2" = --session ] && [ "$3" = --timeout ] || exit 1
    case "$5" in
        org.kde.KWin) touch window-manager ;;
        org.kde.plasmashell)
            # Simulate the shell acquiring its bus name after 60 seconds.
            [ -e window-manager ] && [ "$4" -ge 60 ] && [ ! -e block ] || exit 1
            touch shell
            ;;
        *) exit 1 ;;
    esac
    exit 0
fi
[ "$1" = call ] && [ -e shell ] || exit 1
for argument do :; done
if [ "$argument" = layout ]; then
    touch changed-layout
    echo LAYOUT_OK
elif [ -e first-probe ]; then
    echo DESKTOP_READY
else
    touch first-probe
    echo "No desktop yet"
fi
MOCK
chmod +x gdbus
echo layout > layout.js
touch block
if /bin/sh check >log 2>&1; then exit 1; fi
grep -q 'org.kde.plasmashell' log
[[ ! -e session-ready ]]
rm block
touch .config/.pocket-layout-pending
/bin/sh check
[[ -e session-ready && -e changed-layout && -e first-probe && ! -e .config/.pocket-layout-pending ]]
rm session-ready changed-layout
/bin/sh check
[[ -e session-ready && ! -e changed-layout ]]
echo PLASMA_SESSION_PASS
