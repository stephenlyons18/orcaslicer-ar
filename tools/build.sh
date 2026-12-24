#!/bin/bash
# Builds the engine and its dependencies (Linux / WSL; run tools/setup-wsl.sh first).
#   usage: tools/build.sh fetch|deps|core [arm64-v8a|x86_64]     (default ABI: arm64-v8a, the headset)
#   fetch  the pinned engine and OrcaSlicer sources, our patches applied
#   deps   Boost, TBB, CGAL, OCCT, OpenVDB, ... (long, once per ABI; finished ones are skipped)
#   core   liborcacore.so (incremental)
set -euo pipefail
source "$(dirname "$0")/env.sh"
STEP=${1:?usage: tools/build.sh fetch|deps|core [abi]}; ABI=${2:-arm64-v8a}; SHORT=${ABI/arm64-v8a/arm64}
if [ "$STEP" = fetch ]; then
  [ -d "$AR_ENGINE/.git" ] || git clone https://github.com/LucasCoraca/orcaslicer-android.git "$AR_ENGINE"
  if [ -n "$(git -C "$AR_ENGINE" status --porcelain -uno)" ]; then echo "engine has local changes; not touching it" >&2; exit 1; fi
  git -C "$AR_ENGINE" checkout -q "$AR_ENGINE_COMMIT" && (cd "$AR_ENGINE" && ./fetch-sources.sh)
  for p in "$AR_REPO"/patches/*.patch; do git -C "$AR_ENGINE" apply "$p" && echo "applied $(basename "$p")"; done
  exit 0
fi
[ "$(git -C "$AR_ENGINE" rev-parse HEAD)" = "$AR_ENGINE_COMMIT" ] || { echo "engine is not at $AR_ENGINE_COMMIT" >&2; exit 1; }

stage_python() {   # CPython's own Android build, laid out as the engine expects it
  local dst=$AR_ENGINE/deps-android/$ABI/usr/local/libpython
  [ -e "$dst/lib/libpython3.14.so" ] || { mkdir -p "$dst"; cp -a "$AR_TOOLS/python-android/$ABI/prefix/." "$dst/"; }
}
keystore() {
  [ -s "$ORCA_KEYSTORE" ] || keytool -genkeypair -keystore "$ORCA_KEYSTORE" -storepass android -keypass android \
    -alias orcadebug -keyalg RSA -keysize 2048 -validity 10000 -dname "CN=OrcaSlicer AR debug"
}
cd "$AR_ENGINE"
case $STEP in
  deps) stage_python; ./configure-deps.sh "$ABI"; ./run-deps.sh "$SHORT" ;;
  core) stage_python; keystore; cp -u "$AR_REPO"/native/engine/{Ar.cpp,orca_ar.h} mobile/core/src/
        [ -f "build/engine-$ABI/CMakeCache.txt" ] || ./configure-engine.sh "$ABI" -DORCA_MOBILE_CORE=ON
        nice -n 10 ninja -C "build/engine-$ABI" -j"$JOBS" orcacore ;;
  *) echo "unknown step $STEP" >&2; exit 2 ;;
esac
