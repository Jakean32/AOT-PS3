#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# SPDX-FileCopyrightText: 2027 AOT-PS3 contributors
#
# Builds the installable Android shell APK.
#
#   ANDROID_NDK_HOME=... ANDROID_SDK_ROOT=... JAVA_HOME=... android/build_apk.sh [out-dir]
#
# Requirements: NDK r28+, SDK platform android-35, build-tools 35.x, JDK 17+,
# CMake 3.27+, Ninja. No Gradle: the app has one activity, no resources and no
# libraries, so the APK is assembled from aapt2, d8 and apksigner directly. A
# Gradle project can replace this script when the UI grows.

set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/.." && pwd)"

: "${ANDROID_NDK_HOME:?set ANDROID_NDK_HOME to NDK r28 or newer}"
: "${ANDROID_SDK_ROOT:?set ANDROID_SDK_ROOT to an SDK with platform android-35 and build-tools 35.x}"
: "${JAVA_HOME:?set JAVA_HOME to a JDK 17 or newer}"

out_dir="${1:-$root/dist}"
build_tools="${ANDROID_BUILD_TOOLS:-$(find "$ANDROID_SDK_ROOT/build-tools" -maxdepth 1 -mindepth 1 -type d | sort -V | tail -1)}"
platform_jar="${ANDROID_PLATFORM_JAR:-$(find "$ANDROID_SDK_ROOT/platforms" -maxdepth 2 -name android.jar | sort -V | tail -1)}"

[ -x "$build_tools/aapt2" ] || { echo "aapt2 not found under $build_tools" >&2; exit 1; }
[ -f "$platform_jar" ] || { echo "android.jar not found; set ANDROID_PLATFORM_JAR" >&2; exit 1; }

export PATH="$JAVA_HOME/bin:$PATH"
export ANDROID_NDK_HOME
export ANDROID_NDK_ROOT="$ANDROID_NDK_HOME"
export ANDROID_SDK_ROOT

mkdir -p "$out_dir"
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT

echo "== native (arm64-v8a, 16 KB pages) =="
cmake --preset android-arm64-release -DAOTPS3_NDK="$ANDROID_NDK_HOME" >/dev/null
cmake --build --preset android-arm64-release --target aotps3_app

native_dir="$root/build/android-arm64-release/android/app"
libs=("$native_dir/libaotps3_app.so" "$root/build/android-arm64-release/runtime/libaotps3.so")
for lib in "${libs[@]}"; do
    [ -f "$lib" ] || { echo "missing $lib" >&2; exit 1; }
done

echo "== java =="
mkdir -p "$work/classes" "$work/pkg/lib/arm64-v8a"
javac --release 17 -Xlint:all -Werror -d "$work/classes" \
    -classpath "$platform_jar" \
    "$root/android/app/java/dev/aotps3/MainActivity.java"

mapfile -t class_files < <(find "$work/classes" -name '*.class')
"$JAVA_HOME/bin/java" -cp "$build_tools/lib/d8.jar" com.android.tools.r8.D8 \
    --release --min-api 29 --lib "$platform_jar" \
    --output "$work/pkg" "${class_files[@]}"

cp "${libs[@]}" "$work/pkg/lib/arm64-v8a/"

echo "== package =="
"$build_tools/aapt2" link \
    -o "$work/base.apk" \
    -I "$platform_jar" \
    --manifest "$root/android/app/AndroidManifest.xml" \
    --min-sdk-version 29 --target-sdk-version 35 \
    --version-code 2 --version-name 0.2.0-prerelease

python3 - "$work/pkg" "$work/base.apk" <<'PY'
import pathlib, sys, zipfile
pkg, apk = pathlib.Path(sys.argv[1]), sys.argv[2]
with zipfile.ZipFile(apk, "a", zipfile.ZIP_DEFLATED) as z:
    for path in sorted(pkg.rglob("*")):
        if path.is_file():
            z.write(path, path.relative_to(pkg).as_posix())
PY

echo "== align and sign =="
"$build_tools/zipalign" -p -f 4 "$work/base.apk" "$work/aligned.apk"

# Signing key. CI supplies a stable key through environment variables; without
# them the script makes a throwaway debug key, which is enough for sideloading
# but not for an update of an earlier install.
keystore="${AOTPS3_KEYSTORE:-$root/dist/debug.keystore}"
ks_alias="${AOTPS3_KEY_ALIAS:-androiddebugkey}"
ks_pass="${AOTPS3_KEYSTORE_PASS:-android}"
key_pass="${AOTPS3_KEY_PASS:-$ks_pass}"

if [ ! -f "$keystore" ]; then
    [ -n "${AOTPS3_KEYSTORE:-}" ] && { echo "keystore $keystore not found" >&2; exit 1; }
    mkdir -p "$(dirname "$keystore")"
    keytool -genkeypair -keystore "$keystore" -storepass "$ks_pass" -keypass "$key_pass" \
        -alias "$ks_alias" -keyalg RSA -keysize 2048 -validity 10000 \
        -dname "CN=Android Debug,O=Android,C=US" >/dev/null 2>&1
fi

apk="$out_dir/aotps3-prerelease-0.2.0.apk"
sign() {
    "$build_tools/apksigner" sign --ks "$keystore" --ks-pass "pass:$ks_pass" \
        --ks-key-alias "$ks_alias" --key-pass "pass:$1" \
        --out "$apk" "$work/aligned.apk"
}

# PKCS#12 stores can only hold one password, so a key password that differs
# from the store password is ignored when the store was made that way. Retry
# with the store password before giving up.
if ! sign "$key_pass"; then
    rm -f "$apk"
    if [ "$key_pass" = "$ks_pass" ]; then
        echo "signing failed" >&2
        exit 1
    fi
    echo "key password rejected, retrying with the store password" >&2
    sign "$ks_pass" || { echo "signing failed" >&2; exit 1; }
fi
"$build_tools/apksigner" verify "$apk"

echo
echo "built: $apk ($(du -h "$apk" | cut -f1))"
