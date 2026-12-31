#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
WORK="$ROOT/build/apk"
DIST="$ROOT/dist"
BLOOD_SO="$ROOT/build/libbloodread.so"

SDK="${ANDROID_HOME:-${ANDROID_SDK_ROOT:-}}"
if [[ -z "$SDK" || ! -d "$SDK" ]]; then
  echo "ANDROID_HOME or ANDROID_SDK_ROOT must point to the Android SDK." >&2
  exit 1
fi

NDK="${ANDROID_NDK_HOME:-${ANDROID_NDK_ROOT:-${NDK_HOME:-}}}"
if [[ -z "$NDK" || ! -d "$NDK" ]]; then
  echo "ANDROID_NDK_HOME must point to the Android NDK." >&2
  exit 1
fi

BT="$(ls -d "$SDK"/build-tools/* | sort -V | tail -n1)"
PLATFORM="$(ls -d "$SDK"/platforms/android-* | sort -V | tail -n1)"
ANDROID_JAR="$PLATFORM/android.jar"
STRIP="$(find "$NDK/toolchains/llvm/prebuilt" -name llvm-strip | head -n1)"

cleanup() {
  rm -rf "$ROOT/build"
}
trap cleanup EXIT

mkdir -p "$ROOT/build" "$DIST" "$WORK/classes" "$WORK/dex" "$WORK/lib/arm64-v8a"

(
  cd "$ROOT"
  unset BLOOD_CC
  blood build bloodread_android.main --emit cdylib --target android-arm64 -o "$BLOOD_SO"
)

SO_PATH="$WORK/lib/arm64-v8a/libbloodread.so"
cp "$BLOOD_SO" "$SO_PATH"
"$STRIP" --strip-unneeded "$SO_PATH"

mapfile -t JAVA_FILES < <(find "$ROOT/android_app/android/java" "$ROOT/native/java" -name "*.java" | sort)
javac -source 11 -target 11 -cp "$ANDROID_JAR" -d "$WORK/classes" "${JAVA_FILES[@]}"

mapfile -t CLASS_FILES < <(find "$WORK/classes" -name "*.class" | sort)
"$BT/d8" --min-api 28 --lib "$ANDROID_JAR" --output "$WORK/dex" "${CLASS_FILES[@]}"

"$BT/aapt2" compile --dir "$ROOT/native/res" -o "$WORK/res.zip"
"$BT/aapt2" link -I "$ANDROID_JAR" --manifest "$ROOT/native/AndroidManifest.xml" \
  --min-sdk-version 28 --target-sdk-version 35 \
  --version-code 7 --version-name "${VERSION_NAME:-0.4.0}" \
  "$WORK/res.zip" \
  -o "$WORK/unsigned.apk"

(
  cd "$WORK"
  cp "$WORK/dex/classes.dex" "$WORK/classes.dex"
  zip -q -u "$WORK/unsigned.apk" classes.dex
  zip -q -0 -u "$WORK/unsigned.apk" lib/arm64-v8a/libbloodread.so
)

"$BT/zipalign" -f -p 4 "$WORK/unsigned.apk" "$WORK/aligned.apk"

KS="${HOME}/.android/debug.keystore"
if [[ ! -f "$KS" ]]; then
  mkdir -p "${HOME}/.android"
  keytool -genkey -v -keystore "$KS" -storepass android -alias androiddebugkey \
    -keypass android -keyalg RSA -keysize 2048 -validity 10000 \
    -dname "CN=Android Debug,O=Android,C=US"
fi

FINAL_APK="$DIST/bloodread.apk"
"$BT/apksigner" sign --ks "$KS" --ks-pass pass:android --key-pass pass:android \
  --out "$FINAL_APK" "$WORK/aligned.apk"

echo "Built $FINAL_APK ($(wc -c < "$FINAL_APK") bytes, libbloodread.so stripped: $(wc -c < "$SO_PATH") bytes)"
