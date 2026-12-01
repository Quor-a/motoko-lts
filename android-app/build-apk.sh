#!/bin/bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")" && pwd)"
SDK="${ANDROID_SDK_ROOT:-/home/user/android-sdk}"
BT="$SDK/build-tools/34.0.0"
AJ="$SDK/platforms/android-34/android.jar"
JAVA_HOME="${JAVA_HOME:-$(dirname "$(dirname "$(readlink -f "$(command -v javac)")")")}"
OUT="$ROOT/build"
APK="$OUT/motoko-lts-app-debug.apk"

rm -rf "$OUT"
mkdir -p "$OUT/classes" "$OUT/dex" "$OUT/res"

"$BT/aapt2" compile --dir "$ROOT/app/src/main/res" -o "$OUT/res.zip"
"$BT/aapt2" link -o "$OUT/base.apk" \
  -I "$AJ" --manifest "$ROOT/app/src/main/AndroidManifest.xml" \
  -A "$ROOT/app/src/main/assets" --auto-add-overlay \
  "$OUT/res.zip"

"$JAVA_HOME/bin/javac" -source 8 -target 8 -encoding UTF-8 \
  -classpath "$AJ":"$ROOT/libs/xz-1.9.jar:$ROOT/libs/shizuku-api.jar:$ROOT/libs/shizuku-provider.jar:$ROOT/libs/shizuku-aidl.jar" \
  -d "$OUT/classes" $(find "$ROOT/app/src/main/java" -name '*.java')

"$BT/d8" --lib "$AJ" --min-api 24 --output "$OUT/dex" \
  $(find "$OUT/classes" -name '*.class') "$ROOT/libs/xz-1.9.jar" \
  "$ROOT/libs/shizuku-api.jar" "$ROOT/libs/shizuku-provider.jar" "$ROOT/libs/shizuku-aidl.jar"

cp "$OUT/base.apk" "$OUT/unsigned.apk"
(cd "$OUT/dex" && zip -q "$OUT/unsigned.apk" classes.dex)

KS="$ROOT/debug.keystore"
if [ ! -f "$KS" ]; then
  "$JAVA_HOME/bin/keytool" -genkeypair -keystore "$KS" -alias motoko \
    -storepass motoko123 -keypass motoko123 -keyalg RSA -keysize 2048 -validity 10000 \
    -dname "CN=Motoko LTS, OU=Dev, O=Motoko, L=NA, S=NA, C=NA" >/dev/null
fi

"$BT/zipalign" -f 4 "$OUT/unsigned.apk" "$OUT/aligned.apk"
"$BT/apksigner" sign --ks "$KS" --ks-pass pass:motoko123 --key-pass pass:motoko123 \
  --out "$APK" "$OUT/aligned.apk"
echo "APK: $APK ($(du -h "$APK" | cut -f1))"
