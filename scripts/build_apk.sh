#!/usr/bin/env bash
# Builds the PocketLinux Android app without Gradle: aapt2, javac, d8, check_api, zipalign, apksigner.
# Packages build/android/pocketlinux as lib/arm64-v8a/libpocketlinux.so,
# pntsound as libpntsound.so, pntvk as libpntvk.so, and pntgl as libpntgl.so.
# POCKETLINUX_APP_ID=com.pocketlinux.app.test builds a side-by-side test APK.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SDK="${ANDROID_HOME:-${ANDROID_SDK_ROOT:-/opt/android-sdk}}"
BT="$(ls -d "$SDK"/build-tools/* | sort -V | tail -1)"
PLATFORM="$(ls -d "$SDK"/platforms/android-* | sort -V | tail -1)"
ANDROID_JAR="$PLATFORM/android.jar"
JAVAC="${JAVA_HOME:+$JAVA_HOME/bin/}javac"

OUT="$ROOT/build-apk"
ID="${POCKETLINUX_APP_ID:-com.pocketlinux.app}"
profile=
lab=${PLX_GRAPHICS_LAB:-${PLX_GPU_TEST:-false}}
ABI=arm64-v8a
NATIVE="$ROOT/build/android"
BINS=(pocketlinux pocketlinux_host plxsetup)
NDK="${ANDROID_NDK_HOME:-$(ls -d "$SDK"/ndk/* 2>/dev/null | sort -V | tail -1)}"
if [[ "${1:-}" == --emulator ]]; then
  [[ -z "${POCKETLINUX_RELEASE:-}" ]] || exit 2
  ABI=x86_64
  ID=com.pocketlinux.app.test
  if [[ "${PLX_TEST_XFCE:-false}" == true ]]; then ID=com.pocketlinux.app.xfce; fi
  if [[ "${PLX_TEST_PLASMA:-false}" == true ]]; then ID=com.pocketlinux.app.plasma; fi
  OUT="$ROOT/build/emulator-apk"
  NATIVE="$ROOT/build/ndk-test"
  cmake -S "$ROOT" -B "$NATIVE" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_TOOLCHAIN_FILE="$NDK/build/cmake/android.toolchain.cmake" \
    -DANDROID_ABI=x86_64 -DANDROID_PLATFORM=android-29
  if [[ "$lab" == true ]]; then BINS+=(pntgl pntvk); fi
  cmake --build "$NATIVE" --target "${BINS[@]}" plxframe
else
  "$ROOT/scripts/build_native.sh"
  BINS+=(pntsound pntvk pntgl)
fi

rm -rf "$OUT"
mkdir -p "$OUT/res" "$OUT/classes" "$OUT/dex" "$OUT/apk/lib/$ABI" "$OUT/apk/assets"

sed "s/com\.pocketlinux\.app\.files/$ID.files/" "$ROOT/app/AndroidManifest.xml" > "$OUT/AndroidManifest.xml"
if [[ "$ID" == com.pocketlinux.app.test ]]; then
  sed -i.bak 's|android:label="@string/app_name"|android:label="PocketLinux Test"|' "$OUT/AndroidManifest.xml"
  rm "$OUT/AndroidManifest.xml.bak"
elif [[ "$ID" == com.pocketlinux.app.xfce || "$ID" == com.pocketlinux.app.plasma ]]; then
  profile="${ID##*.}"
  if [[ "$ABI" == x86_64 ]]; then
    url="http://127.0.0.1:17891/root.tar.zst"
    bytes="${PLX_TEST_SIZE:?}"
    sha="${PLX_TEST_SHA256:?}"
  elif [[ "$profile" == plasma ]]; then
    url=https://github.com/GHDD02/PocketLinux/releases/download/plasma-0.6.0-rc1/debian13-arm64-plasma.tar.zst
    bytes=1176929122
    sha=86233f069c3cdb3d8d9758cf9474dbffb5cab984987e4848941895989b2a810e
  else
    url=https://github.com/GHDD02/PocketLinux/releases/download/xfce-0.5.0-rc1/debian13-arm64-xfce.tar.zst
    bytes=916266446
    sha=466e511c377cb232e9fc269c1728fb9355ad1e53d8ee9df880c514198031c942
    [[ "${POCKETLINUX_XFCE_SHA256:-$sha}" == "$sha" ]] || { echo 'Wrong Xfce image for this APK'; exit 1; }
  fi
  [[ "$sha" =~ ^[0-9a-f]{64}$ && "$bytes" =~ ^[0-9]+$ ]]
  cp -R "$ROOT/desktop/$profile/defaults" "$OUT/apk/assets/$profile"
  if [[ "$profile" == plasma ]]; then
    if [[ "$ABI" == x86_64 ]]; then
      sed -i '/^exec plasmashell/i /bin/sh /tmp/probe &' "$OUT/apk/assets/plasma/workspace"
    fi
    sed -i 's/versionCode="4"/versionCode="10"/;s/versionName="0.4.0"/versionName="0.6.0-rc4"/' "$OUT/AndroidManifest.xml"
  else
    sed -i 's/versionCode="4"/versionCode="6"/;s/versionName="0.4.0"/versionName="0.5.0-rc2"/' "$OUT/AndroidManifest.xml"
    "$ROOT/scripts/desktop_assets.sh" "$OUT/apk/assets/xfce" "$ABI" --background-only
  fi
  if [[ "$lab" == true && "$profile" == plasma ]]; then
    sed -i 's/versionCode="10"/versionCode="11"/;s/versionName="0.6.0-rc4"/versionName="0.6.0-rc5-lab"/' "$OUT/AndroidManifest.xml"
  fi
  printf '%s\n' "$sha" "$bytes" "$url" > "$OUT/apk/assets/$profile.sha256"
  sed -i "s|android:label=\"@string/app_name\"|android:label=\"PocketLinux ${profile^}\"|;s|@drawable/ic_launcher|@drawable/ic_$profile|;s|@style/App\"|@style/Xfce\"|" "$OUT/AndroidManifest.xml"
fi
EXTRA_TESTS=()
if [[ "$ABI" == x86_64 && "$profile" == plasma ]]; then
  sed -i '/<\/manifest>/i\    <instrumentation android:name="com.pocketlinux.app.FrameTest" android:targetPackage="com.pocketlinux.app.plasma" />' "$OUT/AndroidManifest.xml"
  EXTRA_TESTS+=("$ROOT/tests/android/FrameTest.java")
  if [[ "${PLX_GPU_TEST:-false}" == true ]]; then
    sed -i '/<\/manifest>/i\    <instrumentation android:name="com.pocketlinux.app.CodecTest" android:targetPackage="com.pocketlinux.app.plasma" />' "$OUT/AndroidManifest.xml"
    EXTRA_TESTS+=("$ROOT/tests/android/CodecTest.java")
  fi
  if [[ "${PLX_DISPLAY_ONLY:-false}" == true ]]; then
    sed -i '/<\/application>/i\        <activity android:name="com.pocketlinux.app.ScreenActivity" android:screenOrientation="landscape" android:launchMode="singleTask" android:exported="true" />' "$OUT/AndroidManifest.xml"
    EXTRA_TESTS+=("$ROOT/tests/android/ScreenActivity.java")
  fi
fi
if [[ "$ABI" == x86_64 && "$ID" == com.pocketlinux.app.test ]]; then
  sed -i '/<\/manifest>/i\    <instrumentation android:name="com.pocketlinux.app.RestartTest" android:targetPackage="com.pocketlinux.app.test" />' "$OUT/AndroidManifest.xml"
  EXTRA_TESTS+=("$ROOT/tests/android/RestartTest.java")
fi
if [[ -z "${profile:-}" ]]; then
  "$ROOT/scripts/desktop_assets.sh" "$OUT/apk/assets/desktop" "$ABI"
fi
"$BT/aapt2" compile --dir "$ROOT/app/res" -o "$OUT/res/compiled.zip"
"$BT/aapt2" link -o "$OUT/base.apk" -I "$ANDROID_JAR" \
  --manifest "$OUT/AndroidManifest.xml" --rename-manifest-package "$ID" --java "$OUT/gen" \
  $([[ -n "${POCKETLINUX_RELEASE:-}" ]] || echo --debug-mode) \
  "$OUT/res/compiled.zip"

"$JAVAC" --release 17 -nowarn -classpath "$ANDROID_JAR" -d "$OUT/classes" \
  "${EXTRA_TESTS[@]}" $(find "$ROOT/app/src" "$OUT/gen" -name '*.java')
# Run the real Android-side parser on the JVM before packaging. The test
# never opens an Android socket and its classes stay outside classes.dex.
"$JAVAC" --release 17 -classpath "$ANDROID_JAR:$OUT/classes" -d "$OUT/tests" \
  "$ROOT/tests/android/LinkTest.java"
"${JAVA_HOME:+$JAVA_HOME/bin/}java" -ea -cp "$OUT/tests:$OUT/classes:$ANDROID_JAR" com.pocketlinux.app.LinkTest

"$BT/d8" --release --min-api 26 --lib "$ANDROID_JAR" --output "$OUT/dex" \
  $(find "$OUT/classes" -name '*.class')
[[ ! -f "$PLATFORM/data/api-versions.xml" ]] ||
  "$ROOT/scripts/check_api.py" "$BT/dexdump" "$PLATFORM/data/api-versions.xml" "$OUT/dex/classes.dex"

for bin in "${BINS[@]}"; do
  cp "$NATIVE/$bin" "$OUT/apk/lib/$ABI/lib$bin.so"
done
cp "$NATIVE/libplxframe.so" "$OUT/apk/lib/$ABI/"
if [[ "$lab" == true && "$profile" == plasma ]]; then
  arch=x86_64
  if [[ "$ABI" == arm64-v8a ]]; then arch=aarch64; fi
  ANDROID_NDK_HOME="$NDK" "$ROOT/scripts/build_virgl.sh" "$arch" "$OUT/virgl"
  cp "$OUT/virgl/libplxvirgl.so" "$OUT/apk/lib/$ABI/"
  cp "$OUT/virgl/"*.txt "$OUT/apk/assets/"
  cp -R "$ROOT/driver/video/fixtures" "$OUT/apk/assets/codecs"
fi
STRIP="$(ls "$NDK"/toolchains/llvm/prebuilt/*/bin/llvm-strip 2>/dev/null | head -1 || true)"
[[ -n "$STRIP" ]] && "$STRIP" --strip-debug "$OUT"/apk/lib/"$ABI"/*.so

if [[ "$ABI" == arm64-v8a ]]; then "$ROOT/scripts/check_elf_pages.py" "$OUT/apk/lib/$ABI"; fi

cp "$OUT/base.apk" "$OUT/unsigned.apk"
(cd "$OUT/dex" && zip -q -X "$OUT/unsigned.apk" classes.dex)
(cd "$OUT/apk" && zip -q -X -r "$OUT/unsigned.apk" lib assets)

"$BT/zipalign" -f -p 4 "$OUT/unsigned.apk" "$OUT/aligned.apk"
KS="${POCKETLINUX_KEYSTORE:-$HOME/.android/debug.keystore}"
"$BT/apksigner" sign --ks "$KS" --ks-pass "pass:${POCKETLINUX_KS_PASS:-android}" \
  --out "$OUT/PocketLinux.apk" "$OUT/aligned.apk"
echo "[apk] $OUT/PocketLinux.apk"
