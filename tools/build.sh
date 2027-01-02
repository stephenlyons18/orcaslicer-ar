#!/bin/bash
# Builds the engine and its dependencies (Linux / WSL; run tools/setup-wsl.sh first).
#   usage: tools/build.sh fetch|deps|core|apk [arm64-v8a|x86_64]     (default ABI: arm64-v8a, the headset)
#   fetch  the pinned engine and OrcaSlicer sources, our patches applied; again after the patches changed
#   patch <name>   edits made in the engine tree since -> patches/<next number>-<name>.patch
#   deps   Boost, TBB, CGAL, OCCT, OpenVDB, ... (long, once per ABI; finished ones are skipped)
#   core   liborcacore.so (incremental)
#   apk    core, the headset library and the app, optimized -> dist/OrcaSlicer-AR.apk
# The dev builds on GitHub (.github/workflows/apk.yml) do not compile the engine, they take it ready made:
#   engine-key    names the engine that patches/, native/engine/ and the pinned commit give
#   engine-push   uploads the engine of the last "apk" under that name; needed before a merge that changes the key
#   app           the APK from the uploaded engine; needs no engine sources
set -euo pipefail
main() {   # read whole before it runs, so editing this file never disturbs a build in progress
source "$(dirname "$0")/env.sh"
AR_SELF="$(cd "$(dirname "$0")" && pwd)/build.sh"
STEP=${1:?usage: tools/build.sh fetch|patch|deps|core|apk|engine-key|engine-push|app [abi]}; ABI=${2:-arm64-v8a}; SHORT=${ABI/arm64-v8a/arm64}
patched_new() { cat "$AR_ENGINE/.git/orca-ar-patched.new" 2>/dev/null || true; }      # files that only exist because of our patches: git does not track them
engine_diff() { (cd "$AR_ENGINE"; git diff HEAD; patched_new | while read -r f; do echo "$f"; cat "$f" 2>/dev/null || true; done) | sha256sum | cut -c1-16; }
get_engine() {   # the pinned engine with our patches; ours are replaced when they changed, other edits are never touched
  [ -d "$AR_ENGINE/.git" ] || git clone -q https://github.com/LucasCoraca/orcaslicer-android.git "$AR_ENGINE"
  local mark=$AR_ENGINE/.git/orca-ar-patched n
  if [ -n "$(git -C "$AR_ENGINE" status --porcelain -uno)" ]; then
    [ "$(cat "$mark" 2>/dev/null)" = "$(engine_diff)" ] || { echo "engine has local changes; not touching it" >&2; exit 1; }
    git -C "$AR_ENGINE" checkout -q -- .
    while read -r n; do rm -f "$AR_ENGINE/$n"; done < "$mark.new"
  fi
  git -C "$AR_ENGINE" checkout -q "$AR_ENGINE_COMMIT"
  for n in "$AR_REPO"/patches/*.patch; do git -C "$AR_ENGINE" apply "$n"; echo "applied $(basename "$n")"; done
  mark_patched
}
mark_patched() {   # what the tree holds now is ours: its diff, and the files that only exist because of the patches
  cat "$AR_REPO"/patches/*.patch | sed -n '/^--- \/dev\/null/{n;s/^+++ b\///p}' > "$AR_ENGINE/.git/orca-ar-patched.new"
  patched_new | (cd "$AR_ENGINE"; xargs -r git reset -q --); engine_diff > "$AR_ENGINE/.git/orca-ar-patched"      # (no longer "added", or the next diff differs)
}
new_patch() {   # <name>: the engine tree minus its commit and our patches; a file that is new there counts after "git add -N"
  local t n p; t=$(mktemp -d); n=$(printf %04d $((10#$(ls "$AR_REPO/patches" | tail -1 | cut -c1-4) + 1)))
  git -C "$AR_ENGINE" archive HEAD mobile | tar -x -C "$t"
  (cd "$t"; git init -q; for p in "$AR_REPO"/patches/*.patch; do git apply "$p"; done; git add -A; git -c user.name=x -c user.email=x commit -qm base
   { git -C "$AR_ENGINE" diff --name-only HEAD; patched_new; } | while read -r p; do mkdir -p "$(dirname "$p")"; cp "$AR_ENGINE/$p" "$p"; done; git add -AN; git diff --no-color) > "$t.patch"
  [ -s "$t.patch" ] || { echo "no edits beyond our patches" >&2; exit 1; }
  mv "$t.patch" "$AR_REPO/patches/$n-$1.patch"; rm -rf "$t"; mark_patched; echo "patches/$n-$1.patch"; exit 0
}
engine_key() {   # what the compiled engine depends on (the patches to the app's Kotlin are not part of it)
  local LC_ALL=C                                  # the files in the same order on every machine
  { echo "$AR_ENGINE_COMMIT"; grep -l ' b/mobile/core/' "$AR_REPO"/patches/*.patch | xargs cat; cat "$AR_REPO"/native/engine/* "$AR_REPO"/native/printer/*; } | sha256sum | cut -c1-12
}
case $STEP in
  fetch) get_engine; (cd "$AR_ENGINE" && ./fetch-sources.sh); exit 0 ;;
  patch) new_patch "${2:?usage: tools/build.sh patch <name>}" ;;
  engine-key) engine_key; exit 0 ;;
  app) get_engine ;;
esac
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
  local f=mobile/app/app/src/arm64 k; local j=$f/java/org/orcaport/mobile/ar; mkdir -p "$j"
  rm -f "${j:?}"/*.kt      # our copies only; else a file that is missing here still builds on the computer that had it
  cp "$AR_REPO/app/AndroidManifest.xml" "$f/"
  for k in "$AR_REPO"/app/*.kt; do [ "${k##*/}" = PanelWindows.kt ] || cp "$k" "$j/"; done
  local m=mobile/app/app/src/main/java/org/orcaport/mobile/ar; mkdir -p "$m"; cp "$AR_REPO/app/PanelWindows.kt" "$m/"   # used by all of the app's screens
}
headset_lib() {   # <liborcacore.so>: the OpenXR part, next to the engine's libraries in the APK
  local S=mobile/app/app/build/staging B; mkdir -p "$S/jni/arm64-v8a" "$S/assets-arm64-v8a/models"
  B=$ORCA_AR_HOME/build-ar-$(printf %s "$AR_REPO" | cksum | cut -d' ' -f1)      # one for each checkout: CMake refuses to share it
  cmake -S "$AR_REPO/native" -B "$B" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_TOOLCHAIN_FILE="$ANDROID_SDK_ROOT/ndk/29.0.14206865/build/cmake/android.toolchain.cmake" \
    -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-28 -DANDROID_STL=c++_shared -DORCACORE="$1"
  ninja -C "$B" -j"$JOBS"
  "$NDK_BIN/llvm-strip" --strip-unneeded -o "$S/jni/arm64-v8a/liborcaar.so" "$B/liborcaar.so"
  cp "$AR_REPO/third_party/openxr/lib/arm64-v8a/libopenxr_loader.so" "$S/jni/arm64-v8a/"
  cp "$AR_REPO"/assets/models/*.glb "$S/assets-arm64-v8a/models/"
}
version() {   # later commits install over earlier ones, whoever built them
  local n; n=$(git -C "$AR_REPO" rev-list --count HEAD)
  export ORCA_AR_VERSION=0.1.$n ORCA_AR_VERSION_CODE=$((1000 + 10 * n))
}
nameless() {   # the libraries hold paths of this computer, with the user's name in them: overwritten, at the same length
  python3 -c 'import sys
old = sys.argv[1].encode(); new = b"/build".ljust(len(old), b"/")[:len(old)]
for f in sys.argv[2:]:
    d = open(f, "rb").read()
    if old in d: open(f, "wb").write(d.replace(old, new))' "$ORCA_AR_HOME" "$@"
}
package() {
  (cd mobile/app && nice -n 19 ./gradlew -q assembleArm64Release); mkdir -p "$AR_REPO/dist"
  cp mobile/app/app/build/outputs/apk/arm64/release/*.apk "$AR_REPO/dist/OrcaSlicer-AR.apk"; ls -l "$AR_REPO/dist"
}
NDK_BIN=$ANDROID_SDK_ROOT/ndk/29.0.14206865/toolchains/llvm/prebuilt/linux-x86_64/bin
cd "$AR_ENGINE"
case $STEP in
  deps) stage_python; ./configure-deps.sh "$ABI"; ./run-deps.sh "$SHORT" ;;
  core) stage_python; keystore; cp -u "$AR_REPO"/native/engine/* "$AR_REPO"/native/printer/* mobile/core/src/
        [ -f "build/engine-$ABI/CMakeCache.txt" ] || ./configure-engine.sh "$ABI" -DORCA_MOBILE_CORE=ON
        nice -n 10 ninja -C "build/engine-$ABI" -j"$JOBS" orcacore ;;
  apk)  "$AR_SELF" core arm64-v8a
        stage_python x86_64   # the engine's script takes the Python standard library from there
        headset_lib "$AR_ENGINE/build/engine-arm64-v8a/mobile-core/liborcacore.so"; stage_app; version
        SKIP_GRADLE=1 mobile/build-mobile.sh arm64-v8a; nameless mobile/app/app/build/staging/jni/arm64-v8a/*.so
        engine_key > mobile/app/app/build/staging/engine-key; package ;;
  engine-push)
        S=mobile/app/app/build/staging; K=$(engine_key)
        [ "$(cat "$S/engine-key" 2>/dev/null)" = "$K" ] || { echo "the last APK has another engine than these sources: run tools/build.sh apk first" >&2; exit 1; }
        F=$ORCA_AR_HOME/engine-$K.tar.gz; tar -C "$S" --exclude=liborcaar.so --exclude=libopenxr_loader.so --exclude=models -czf "$F" jni/arm64-v8a assets assets-arm64-v8a engine-key; ls -l "$F"
        cd "$AR_REPO"; gh release view "engine-$K" >/dev/null 2>&1 || gh release create "engine-$K" --prerelease --title "Compiled engine $K" --notes "Input of the dev builds: tools/build.sh engine-push. Not an app."
        gh release upload "engine-$K" "$F" --clobber ;;
  app)  S=mobile/app/app/build/staging; K=$(engine_key); keystore; mkdir -p "$S" "$ORCA_AR_HOME/dl"
        if [ "$(cat "$S/engine-key" 2>/dev/null)" != "$K" ]; then
          (cd "$AR_REPO" && gh release download "engine-$K" --pattern "engine-$K.tar.gz" --dir "$ORCA_AR_HOME/dl" --clobber) || { echo "engine $K is not uploaded: tools/build.sh apk && tools/build.sh engine-push" >&2; exit 1; }
          rm -rf "$S"; mkdir -p "$S"; tar -C "$S" -xzf "$ORCA_AR_HOME/dl/engine-$K.tar.gz"
        fi
        headset_lib "$AR_ENGINE/$S/jni/arm64-v8a/liborcacore.so"; stage_app; version; package ;;
  *) echo "unknown step $STEP" >&2; exit 2 ;;
esac
}
main "$@"; exit
