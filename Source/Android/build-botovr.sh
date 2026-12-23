#!/usr/bin/env bash
# Builds the Boto VR APK for standalone headsets (Quest 3/3S, XR Elite): one arm64-v8a APK.
#   Source/Android/build-botovr.sh [debug|release]   (default debug)
# debug: signed with the Android debug key. release: unsigned (sign it yourself; no key here).
# ANDROID_SDK_ROOT (else ANDROID_HOME, else ~/Android/Sdk) needs platforms;android-37.0, build-tools;36.0.0 and ndk;28.2.13676358 (r28c).
# N64_LIB: libboto-n64.so for Android, built from Externals/N64 (its README says how). Without it the
# APK has no N64 games.
# JAVA_HOME (default ~/Android/jdk-21): JDK 17 or 21. NATIVE_JOBS (default 4): compiles at once.
set -euo pipefail

[[ -z "${N64_LIB:-}" ]] || N64_LIB="$(realpath -- "$N64_LIB")"
cd "$(dirname "$0")"
KIND="${1:-debug}"
case "$KIND" in
    debug) TASK=assembleQuestDebug ;;
    release) TASK=assembleQuestRelease ;;
    *) echo "error: debug or release, not $KIND" >&2; exit 1 ;;
esac

export ANDROID_SDK_ROOT="${ANDROID_SDK_ROOT:-${ANDROID_HOME:-$HOME/Android/Sdk}}"
export ANDROID_HOME="$ANDROID_SDK_ROOT"
if [[ -z "${JAVA_HOME:-}" && -d "$HOME/Android/jdk-21" ]]; then
    export JAVA_HOME="$HOME/Android/jdk-21"
fi
[[ -f local.properties ]] || echo "sdk.dir=$ANDROID_SDK_ROOT" > local.properties

N64_ARGS=()
rm -rf app/build/n64-libs
if [[ -n "${N64_LIB:-}" ]]; then
    [[ -f "$N64_LIB" ]] || { echo "error: N64_LIB: no file $N64_LIB" >&2; exit 1; }
    mkdir -p app/build/n64-libs/arm64-v8a
    cp "$N64_LIB" app/build/n64-libs/arm64-v8a/libboto-n64.so
    N64_ARGS=("-Pn64Libs=$PWD/app/build/n64-libs")
else
    echo "note: no N64_LIB, so this APK can't start N64 games" >&2
fi

nice -n 19 ionice -c3 ./gradlew --no-daemon --max-workers=2 \
    -PnativeJobs="${NATIVE_JOBS:-4}" "${N64_ARGS[@]}" "app:$TASK"

find app/build/outputs/apk/quest -name '*.apk' -printf '%p %s bytes\n'
