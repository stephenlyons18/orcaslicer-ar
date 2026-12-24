#!/bin/bash
# Builds the engine and its dependencies (Linux / WSL; run tools/setup-wsl.sh first).
#   usage: tools/build.sh fetch|deps|core|apk [arm64-v8a|x86_64]     (default ABI: arm64-v8a, the headset)
#   fetch  the pinned engine and OrcaSlicer sources, our patches applied
#   deps   Boost, TBB, CGAL, OCCT, OpenVDB, ... (long, once per ABI; finished ones are skipped)
#   core   liborcacore.so (incremental)
#   apk    core, the headset library and the app -> dist/OrcaSlicer-AR.apk
set -euo pipefail
main() {   # read whole before it runs, so editing this file never disturbs a build in progress
source "$(dirname "$0")/env.sh"
AR_SELF="$(cd "$(dirname "$0")" && pwd)/build.sh"
STEP=${1:?usage: tools/build.sh fetch|deps|core|apk [abi]}; ABI=${2:-arm64-v8a}; SHORT=${ABI/arm64-v8a/arm64}
if [ "$STEP" = fetch ]; then
  [ -d "$AR_ENGINE/.git" ] || git clone https://github.com/LucasCoraca/orcaslicer-android.git "$AR_ENGINE"
  if [ -n "$(git -C "$AR_ENGINE" status --porcelain -uno)" ]; then echo "engine has local changes; not touching it" >&2; exit 1; fi
  git -C "$AR_ENGINE" checkout -q "$AR_ENGINE_COMMIT" && (cd "$AR_ENGINE" && ./fetch-sources.sh)
  for p in "$AR_REPO"/patches/*.patch; do git -C "$AR_ENGINE" apply "$p" && echo "applied $(basename "$p")"; done
  exit 0
fi
[ "$(git -C "$AR_ENGINE" rev-parse HEAD)" = "$AR_ENGINE_COMMIT" ] || { echo "engine is not at $AR_ENGINE_COMMIT" >&2; exit 1; }

stage_python() {   # CPython's own Android build, laid out as the engine expects it
  local abi=${1:-$ABI}; local dst=$AR_ENGINE/deps-android/$abi/usr/local/libpython
  [ -e "$dst/lib/libpython3.14.so" ] || { mkdir -p "$dst"; cp -a "$AR_TOOLS/python-android/$abi/prefix/." "$dst/"; }
}
keystore() {
  [ -s "$ORCA_KEYSTORE" ] || keytool -genkeypair -keystore "$ORCA_KEYSTORE" -storepass android -keypass android \
    -alias orcadebug -keyalg RSA -keysize 2048 -validity 10000 -dname "CN=OrcaSlicer AR debug"
}
stage_app() {   # the headset activity and manifest, into the engine app's arm64 flavour
  local f=mobile/app/app/src/arm64; mkdir -p "$f/java/org/orcaport/mobile/ar"
  cp "$AR_REPO/app/AndroidManifest.xml" "$f/"; cp "$AR_REPO/app/ArActivity.kt" "$f/java/org/orcaport/mobile/ar/"
}
cd "$AR_ENGINE"
case $STEP in
  deps) stage_python; ./configure-deps.sh "$ABI"; ./run-deps.sh "$SHORT" ;;
  core) stage_python; keystore; cp -u "$AR_REPO"/native/engine/{Ar.cpp,orca_ar.h} mobile/core/src/
        [ -f "build/engine-$ABI/CMakeCache.txt" ] || ./configure-engine.sh "$ABI" -DORCA_MOBILE_CORE=ON
        nice -n 10 ninja -C "build/engine-$ABI" -j"$JOBS" orcacore ;;
  apk)  # the engine, the headset library and the app -> dist/OrcaSlicer-AR.apk (debug build, arm64)
        "$AR_SELF" core arm64-v8a
        stage_python x86_64   # the engine's script takes the Python standard library from there
        S=mobile/app/app/build/staging; mkdir -p "$S/jni/arm64-v8a" "$S/assets-arm64-v8a/models"
        cmake -S "$AR_REPO/native" -B "$ORCA_AR_HOME/build-ar" -G Ninja -DCMAKE_BUILD_TYPE=Release \
          -DCMAKE_TOOLCHAIN_FILE="$ANDROID_SDK_ROOT/ndk/29.0.14206865/build/cmake/android.toolchain.cmake" \
          -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-29 -DANDROID_STL=c++_shared \
          -DORCACORE="$AR_ENGINE/build/engine-arm64-v8a/mobile-core/liborcacore.so"
        ninja -C "$ORCA_AR_HOME/build-ar" -j"$JOBS"
        cp "$ORCA_AR_HOME/build-ar/liborcaar.so" "$AR_REPO/third_party/openxr/lib/arm64-v8a/libopenxr_loader.so" "$S/jni/arm64-v8a/"
        cp "$AR_REPO"/assets/models/*.glb "$S/assets-arm64-v8a/models/"
        stage_app
        mobile/build-mobile.sh arm64-v8a
        mkdir -p "$AR_REPO/dist"; cp mobile/app/app/build/outputs/apk/arm64/debug/*.apk "$AR_REPO/dist/OrcaSlicer-AR.apk"; ls -l "$AR_REPO/dist" ;;
  *) echo "unknown step $STEP" >&2; exit 2 ;;
esac
}
main "$@"; exit
