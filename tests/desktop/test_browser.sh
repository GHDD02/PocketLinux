#!/usr/bin/env bash
# Exercise the old-image prompt without running APT on the build machine.
set -euo pipefail
root="$(cd "$(dirname "$0")/../.." && pwd)"
work="$(mktemp -d "${TMPDIR:-/tmp}/plx-browser.XXXXXXXX")"
trap 'rm -rf "$work"' EXIT
export calls="$work/calls"
export POCKETLINUX_LANGUAGE=ru
cat >"$work/foot" <<'STUB'
#!/bin/sh
echo "foot $*" >>"$calls"
shift 2
exec "$@"
STUB
cat >"$work/apt-get" <<'STUB'
#!/bin/sh
echo "apt-get $*" >>"$calls"
if [ "$1" = update ]; then exit "${update_exit:-0}"; fi
/bin/cp "$PATH/browser-stub" "$PATH/netsurf-gtk"
STUB
cat >"$work/browser-stub" <<'STUB'
#!/bin/sh
echo "${0##*/} $*" >>"$calls"
STUB
chmod +x "$work/"{foot,apt-get,browser-stub}
launch() {
    : > "$calls"
    PATH="$work" /bin/sh "$root/desktop/browser" >"$work/text"
}
launch <<<'n'
grep -q 'Обновить список пакетов' "$work/text"
test "$(wc -l < "$calls")" = 1
if update_exit=1 launch <<<'y'; then exit 1; fi
grep -q '^apt-get update --error-on=any$' "$calls"
test "$(wc -l < "$calls")" = 2
launch <<<'y'
grep -q '^apt-get install .*--no-remove netsurf-gtk$' "$calls"
grep -q '^netsurf-gtk https://www.debian.org/$' "$calls"
launch </dev/null
test "$(cat "$calls")" = 'netsurf-gtk https://www.debian.org/'
cp "$work/browser-stub" "$work/firefox-esr"
launch </dev/null
test "$(cat "$calls")" = 'firefox-esr '
echo BROWSER_PROMPT_PASS
