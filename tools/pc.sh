#!/usr/bin/env bash
# The engine for Linux: the same sources as in the headset's app, as a library a Java program on this computer can load. The first
# part of the PC build (card B16), and a way to try engine commands without a headset. Needs what tools/setup-wsl.sh installs.
#   tools/pc.sh deps        the engine's dependencies; long, once
#   tools/pc.sh core        liborcacore.so; incremental
#   tools/pc.sh console [data folder]    the engine without a window: a line "command {json}" in, a line of JSON out
set -euo pipefail
source "$(dirname "$0")/env.sh"
PC=${ORCA_PC_HOME:-$ORCA_AR_HOME/pc}; HERE=$(cd "$(dirname "$0")/.." && pwd); mkdir -p "$PC/logs"
case ${1:?usage: tools/pc.sh deps|core|console} in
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
    # a Linux without it gets the library from its package, for the build tree only
    [ -e "$PC/gles/usr" ] || ldconfig -p | grep -c "libGLESv2.so.2" > /dev/null || { mkdir -p "$PC/gles"; (cd "$PC/gles" && apt-get download libgles2 && dpkg-deb -x libgles2_*.deb .); }
    [ -f "$PC/core/build.ninja" ] || cmake -S "$AR_ENGINE/orcaslicer-src" -B "$PC/core" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="$P" -DORCA_DEPS_PREFIX="$P" \
      -DCMAKE_PROJECT_OrcaSlicer_INCLUDE="$HERE/pc/core.cmake" -DORCA_PC_GL_HEADERS="$PC/gl" -DORCA_PC_GLES_DIR="$PC/gles/usr/lib/$(uname -m)-linux-gnu" -DORCA_PC_LLD="$(ls -d "$ANDROID_SDK_ROOT"/ndk/*/toolchains/llvm/prebuilt/linux-x86_64/bin | tail -1)" -DORCA_MOBILE_CORE=OFF \
      -DSLIC3R_GUI=OFF -DSLIC3R_STATIC=ON -DSLIC3R_PCH=OFF -DSLIC3R_CAD=ON -DSLIC3R_ENC_CHECK=OFF -DBUILD_TESTS=OFF -DORCA_TOOLS=OFF -DORCA_BUILD_PYTHON_STUBGEN_MODULE=OFF
    nice -n 10 ninja -C "$PC/core" -j"$JOBS" ${KEEP_GOING:+-k0} orcacore ;;
  console)
    mkdir -p "$PC/classes"; javac -d "$PC/classes" "$HERE"/pc/java/org/orcaport/mobile/engine/*.java
    data=${2:-$PC/data}; mkdir -p "$data"
    export LD_LIBRARY_PATH=$PC/gles/usr/lib/$(uname -m)-linux-gnu${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}
    exec java -Djava.library.path="$PC/core/mobile-core" -cp "$PC/classes" org.orcaport.mobile.engine.Console "$AR_ENGINE/build/mobile-resources" "$data" 3>&1 ;;
  *) echo "usage: tools/pc.sh deps|core|console" >&2; exit 1 ;;
esac
