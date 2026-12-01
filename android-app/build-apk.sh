#!/bin/bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")" && pwd)"
SDK="${ANDROID_SDK_ROOT:-/home/user/android-sdk}"
BT="$SDK/build-tools/34.0.0"
AJ="$SDK/platforms/android-34/android.jar"
JAVA_HOME="${JAVA_HOME:-$(dirname "$(dirname "$(readlink -f "$(command -v javac)")")")}"
OUT="$ROOT/build"
APK="$OUT/motoko-lts-app-debug.apk"
NDK="${ANDROID_NDK_ROOT:-$SDK/ndk/29.0.14206865}"
HOST_SRC="$ROOT/../kernel/host/host.c"
JNI_SRC="$ROOT/app/src/main/cpp/host_jni.c"

# Product rule: no QEMU / guest kernel / initramfs / proot in the APK.
for bad in assets/vm assets/proot; do
  if [ -e "$ROOT/app/src/main/$bad" ]; then
    echo "error: $bad exists; this build must not ship QEMU or proot" >&2
    exit 1
  fi
done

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

# Native host bridge: C kernel -> JNI -> HostApi.  Both ABIs are AOT .so files;
# no QEMU, no ptrace, no proot dependency in this call path.
if [ -d "$NDK/toolchains/llvm/prebuilt/linux-x86_64" ]; then
  TC="$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin"
  rm -rf "$OUT/native-lib"
  for pair in "arm64-v8a:aarch64-linux-android24" "x86_64:x86_64-linux-android24"; do
    abi="${pair%%:*}"; triplet="${pair##*:}"
    mkdir -p "$OUT/native-lib/lib/$abi"
    "$TC/$triplet-clang" -shared -fPIC -O2 -Wall -Wextra \
      -I"$ROOT/app/src/main/cpp" \
      -o "$OUT/native-lib/lib/$abi/libmotoko_host.so" \
      "$JNI_SRC" "$HOST_SRC"
    # mk user-space kernel: an interpreter, so one guest image (x86_64) runs on
    # every host ABI without any emulator, VM or ptrace launcher.
    "$TC/$triplet-clang" -O2 -w -fPIE -pie \
      -o "$OUT/native-lib/lib/$abi/libmkexec.so" \
      "$ROOT/../native/mini.c" "$ROOT/../kernel/mk/kernel.c" "$ROOT/../kernel/host/host.c" -lm
  done
else
  echo "warning: NDK not found, building APK without libmotoko_host.so" >&2
fi

cp "$OUT/base.apk" "$OUT/unsigned.apk"
(cd "$OUT/dex" && zip -q "$OUT/unsigned.apk" classes.dex)
if [ -d "$OUT/native-lib" ]; then
  (cd "$OUT/native-lib" && zip -q -r "$OUT/unsigned.apk" lib)
fi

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
