#!/usr/bin/env bash
# The engine for Linux: the same sources as in the headset's app, as a library a Java program on this computer can load. The first
# part of the PC build (card B16), and a way to try engine commands without a headset. Needs what tools/setup-wsl.sh installs.
#   tools/pc.sh deps        the engine's dependencies; long, once
#   tools/pc.sh core        liborcacore.so; incremental
#   tools/pc.sh app [model]  the room in the headset of this computer's OpenXR runtime; the console stays for the rest. docs/PC.md
#   tools/pc.sh test [scenario]    the app with Monado and made-up controllers, no headset (tests/pc_room.py)
#   tools/pc.sh console [data folder]    the engine without a window: a line "command {json}" in, a line of JSON out
set -euo pipefail
source "$(dirname "$0")/env.sh"
PC=${ORCA_PC_HOME:-$ORCA_AR_HOME/pc}; HERE=$(cd "$(dirname "$0")/.." && pwd); mkdir -p "$PC/logs"
RES=${ORCA_PC_RESOURCES:-$AR_ENGINE/build/mobile-resources}; LIBS=usr/lib/$(uname -m)-linux-gnu
# a Linux without this library gets it from its package, with what that needs, for the build tree only: lib <folder> <package> <library>
# (with a package list of its own, up to date: this computer's may name versions that are gone)
apt() { mkdir -p "$PC"/apt/{lists,cache/archives}/partial; apt-get -o Dir::State::Lists="$PC/apt/lists" -o Dir::Cache="$PC/apt/cache" -o Debug::NoLocking=1 "$@"; }
unpack() { mkdir -p "$1/debs"; apt update > "$PC/logs/apt.log" 2>&1 || true; (cd "$1/debs" && apt download $(apt install -s --no-install-recommends "${@:2}" | awk '/^Inst/ {print $2}') && for d in *.deb; do dpkg-deb -x "$d" ..; done); }
lib() { [ -e "$PC/$1/usr" ] || ldconfig -p | grep -c "$3" > /dev/null || unpack "$PC/$1" "$2"; }
found() { local own=$PC/$1/$LIBS/$2; if [ -e "$own" ]; then echo "$own"; else ldconfig -p | sed -n "s/.*$2 .*=> //p" | head -1; fi; }
case ${1:?usage: tools/pc.sh deps|core|app|test|console} in
  deps)
    D=$AR_ENGINE/build/deps-linux      # inside the engine's tree: its patch steps count on that
    cmake -S "$AR_ENGINE/orcaslicer-src/deps" -B "$D" -G Ninja -DCMAKE_BUILD_TYPE=Release -DDESTDIR="$PC/prefix" -DDEP_DOWNLOAD_DIR="$AR_ENGINE/dl-cache"
    # the releases have their configure scripts ready made: the GNU tools that would write them again are not needed, nor the one for manuals
    mkdir -p "$PC/bin"; ln -sf /bin/true "$PC/bin/autoreconf"; export PATH=$PC/bin:$PATH AUTOCONF=true AUTOMAKE=true ACLOCAL=true AUTOHEADER=true MAKEINFO=true
    export CMAKE_BUILD_PARALLEL_LEVEL=$JOBS MAKEFLAGS=-j$JOBS      # one after the other, each on several cores; no windows (wxWidgets, GLFW)
    ninja -C "$D" -j1 dep_OCCT-prefix/src/dep_OCCT-stamp/dep_OCCT-configure && cmake -DUSE_XLIB=OFF "$D/dep_OCCT-prefix/src/dep_OCCT-build" > /dev/null      # no windows,
    sed -i "s/defined(HAVE_FREETYPE) \&\& !defined(__ANDROID__)/0 \&\& !defined(__ANDROID__)/" "$D/dep_OCCT-prefix/src/dep_OCCT/src/Visualization/TKService/Font/Font_FontMgr.cxx"      # and no fontconfig: the fonts are Orca's
    ninja -C "$D" -j1 dep_TBB-prefix/src/dep_TBB-stamp/dep_TBB-patch; sed -i 's/:-flto>/:>/' "$D/dep_TBB-prefix/src/dep_TBB/cmake/compilers/GNU.cmake"      # ordinary object files: the linker of the core cannot read GCC's own format
    nice -n 10 ninja -C "$D" -j1 $(printf 'dep_%s ' Boost TBB OpenSSL CURL Cereal Draco NLopt JPEG PNG FREETYPE Eigen CGAL Qhull libnoise SLVS OpenVDB OCCT OpenCV Assimp DataChannel FFMPEG python3) ;;
  core)
    P=$PC/prefix/usr/local; mkdir -p "$PC/gl"
    ln -sfn libpython3.12.so "$P/libpython/lib/libpython3.14.so"      # the headset has 3.14; here it is the one that OrcaSlicer builds for Linux
    cp -ru "$ANDROID_SDK_ROOT"/ndk/*/toolchains/llvm/prebuilt/linux-x86_64/sysroot/usr/include/{EGL,KHR,GLES3} "$PC/gl/"      # Khronos' own headers
    cp -u "$HERE"/native/engine/* "$HERE"/native/printer/* "$AR_ENGINE/mobile/core/src/"
    lib gles libgles2 libGLESv2.so.2
    [ -f "$PC/core/build.ninja" ] || cmake -S "$AR_ENGINE/orcaslicer-src" -B "$PC/core" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="$P" -DORCA_DEPS_PREFIX="$P" \
      -DCMAKE_PROJECT_OrcaSlicer_INCLUDE="$HERE/pc/core.cmake" -DORCA_PC_GL_HEADERS="$PC/gl" -DORCA_PC_GLES_DIR="$PC/gles/$LIBS" -DORCA_PC_LLD="$(ls -d "$ANDROID_SDK_ROOT"/ndk/*/toolchains/llvm/prebuilt/linux-x86_64/bin | tail -1)" -DORCA_MOBILE_CORE=OFF \
      -DSLIC3R_GUI=OFF -DSLIC3R_STATIC=ON -DSLIC3R_PCH=OFF -DSLIC3R_CAD=ON -DSLIC3R_ENC_CHECK=OFF -DBUILD_TESTS=OFF -DORCA_TOOLS=OFF -DORCA_BUILD_PYTHON_STUBGEN_MODULE=OFF
    nice -n 10 ninja -C "$PC/core" -j"$JOBS" ${KEEP_GOING:+-k0} orcacore ;;
  app)
    lib gles libgles2 libGLESv2.so.2; lib openxr libopenxr-loader1 libopenxr_loader.so.1; mkdir -p "$PC/classes"
    [ -f "$PC/app/build.ninja" ] || cmake -S "$HERE/pc" -B "$PC/app" -G Ninja -DCMAKE_BUILD_TYPE=Release -DORCACORE="$PC/core/mobile-core/liborcacore.so" -DORCA_PC_GL_HEADERS="$PC/gl" \
      -DORCA_PC_GLES="$(found gles libGLESv2.so.2)" -DORCA_PC_LOADER="$(found openxr libopenxr_loader.so.1)" > "$PC/logs/app.log"
    ninja -C "$PC/app" -j"$JOBS" >> "$PC/logs/app.log" || { tail -40 "$PC/logs/app.log" >&2; exit 1; }
    javac -d "$PC/classes" "$HERE"/pc/java/org/orcaport/mobile/*/*.java
    data=${ORCA_PC_DATA:-$PC/data}; mkdir -p "$data"
    # until the wizard is there, a first start has this printer; presets.select takes another
    [ -f "$data/OrcaSlicer.conf" ] || echo '{"header":"OrcaSlicer 2.5.0-dev","firstguide":{"finish":true},"app":{"region":"North America","show_hints":false},"models":[{"vendor":"BBL","model":"Bambu Lab A1","nozzle_diameter":"0.4"}],"presets":{"machine":"Bambu Lab A1 0.4 nozzle","filaments":null}}' > "$data/OrcaSlicer.conf"
    export LD_LIBRARY_PATH=$PC/gles/$LIBS:$PC/openxr/$LIBS${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}
    exec java -Djava.awt.headless=true -Djava.library.path="$PC/core/mobile-core:$PC/app" -cp "$PC/classes" org.orcaport.mobile.ar.Room "$RES" "$data" "$HERE/assets/models" "${ORCA_PC_GRAPHICS:-}" ${2:+"$2"} 3>&1 ;;
  test)
    # Monado and every library of it this computer lacks, unpacked beside the build; its devices listen on a port: in a network of their own
    if ! command -v monado-service > /dev/null; then
      export MONADO=${MONADO:-$PC/monado}
      [ -e "$MONADO/usr/bin/monado-service" ] || unpack "$MONADO" monado-service libopenxr1-monado
    fi
    exec unshare -rUn sh -c 'ip link set lo up; exec python3 "$@"' sh "$HERE/tests/pc_room.py" "${@:2}" ;;
  console)
    mkdir -p "$PC/classes"; javac -d "$PC/classes" "$HERE"/pc/java/org/orcaport/mobile/engine/*.java
    data=${2:-$PC/data}; mkdir -p "$data"
    export LD_LIBRARY_PATH=$PC/gles/$LIBS${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}
    exec java -Djava.library.path="$PC/core/mobile-core" -cp "$PC/classes" org.orcaport.mobile.engine.Console "$RES" "$data" 3>&1 ;;
  *) echo "usage: tools/pc.sh deps|core|app|test|console" >&2; exit 1 ;;
esac
