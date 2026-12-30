#!/usr/bin/env bash
# Exercise the non-Android parts of the installer and updater with a JDK.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d "${TMPDIR:-/tmp}/plx-app.XXXXXXXX")"
trap 'rm -rf "$WORK"' EXIT
javac --release 17 -sourcepath "$ROOT/app/src" -d "$WORK" "$ROOT"/tests/app/*.java
for src in "$ROOT"/tests/app/*Test.java; do
  name="$(basename "$src" .java)"
  java -ea -Djava.io.tmpdir="$WORK" -cp "$WORK" "com.pocketlinux.app.$name"
done

"$ROOT/tests/desktop/test_browser.sh"
python3 -B "$ROOT/tests/plasma/test_input.py"
python3 -B "$ROOT/tests/gpu/test_launcher.py"
bash "$ROOT/tests/plasma/test_session.sh"
