#!/bin/bash
# Installs the whole build toolchain under $ORCA_AR_HOME (default ~/orca-ar) on Linux x86_64 / WSL, without sudo.
# Independent downloads run in parallel; finished parts are skipped, so it is safe to run again.
# "tools/setup-wsl.sh app" installs only what "tools/build.sh app" needs (no engine build).
# Running it accepts Google's Android SDK licences (sdkmanager --licenses).
set -euo pipefail
H=${ORCA_AR_HOME:-$HOME/orca-ar}
T=$H/toolchain; SDK=$T/android-sdk; L=$H/logs
PY_VERSION=3.14.3
M4_VERSION=1.4.21   # 1.4.19 does not compile with a C23 compiler (GCC 15 and later)
mkdir -p "$T/bin" "$T/dl" "$SDK" "$L"

get() { [ -s "$2" ] || { curl -fsSL --retry 3 -o "$2.part" "$1" && mv "$2.part" "$2"; }; }

jdk_and_sdk() {
  if [ ! -x "$T/jdk17/bin/java" ]; then
    get "https://api.adoptium.net/v3/binary/latest/17/ga/linux/x64/jdk/hotspot/normal/eclipse" "$T/dl/jdk17.tar.gz"
    mkdir -p "$T/jdk17" && tar xzf "$T/dl/jdk17.tar.gz" -C "$T/jdk17" --strip-components=1
  fi
  export JAVA_HOME=$T/jdk17
  if [ ! -x "$SDK/cmdline-tools/latest/bin/sdkmanager" ]; then
    get https://dl.google.com/android/repository/commandlinetools-linux-11076708_latest.zip "$T/dl/cmdline-tools.zip"
    rm -rf "$SDK/cmdline-tools" && mkdir -p "$SDK/cmdline-tools"
    unzip -q "$T/dl/cmdline-tools.zip" -d "$SDK/cmdline-tools" && mv "$SDK/cmdline-tools/cmdline-tools" "$SDK/cmdline-tools/latest"
  fi
  local sm="$SDK/cmdline-tools/latest/bin/sdkmanager --sdk_root=$SDK"
  (set +o pipefail; yes | $sm --licenses >/dev/null)
  $sm "platform-tools" "platforms;android-34" "build-tools;34.0.0" "cmake;3.22.1" "ndk;29.0.14206865" >/dev/null
}
host_python() {
  [ -x "$T/pyenv/bin/ninja" ] || { python3 -m venv "$T/pyenv" && "$T/pyenv/bin/pip" -q install "cmake>=3.28,<4" ninja; }
  # `zip -q -r out.zip dir` is all the engine's scripts use
  printf '#!/bin/sh\n[ "$1" = -q ] && shift; [ "$1" = -r ] && shift\nexec python3 -m zipfile -c "$@"\n' > "$T/bin/zip"
  chmod +x "$T/bin/zip"
}
host_m4() {
  [ -x "$T/bin/m4" ] && return
  get "https://ftp.gnu.org/gnu/m4/m4-$M4_VERSION.tar.xz" "$T/dl/m4-$M4_VERSION.tar.xz"
  mkdir -p "$T/src" && tar xJf "$T/dl/m4-$M4_VERSION.tar.xz" -C "$T/src"
  cd "$T/src/m4-$M4_VERSION" && ./configure -q --prefix="$T" && make -s -j2 && make -s install
}
android_python() {  # <abi> <triple>: unpacked only; tools/build.sh stages it into the engine's dependency prefix
  get "https://www.python.org/ftp/python/$PY_VERSION/python-$PY_VERSION-$2.tar.gz" "$T/dl/python-$1.tar.gz"
  [ -d "$T/python-android/$1/prefix" ] || { mkdir -p "$T/python-android/$1" && tar xzf "$T/dl/python-$1.tar.gz" -C "$T/python-android/$1"; }
}

declare -A pids
start() { local n=$1; shift; ( set -e; "$@" ) > "$L/setup-$n.log" 2>&1 & pids[$n]=$!; }
start sdk jdk_and_sdk
start host-python host_python
if [ "${1:-}" != app ]; then
  start m4 host_m4
  start python-arm64 android_python arm64-v8a aarch64-linux-android
  start python-x86_64 android_python x86_64 x86_64-linux-android
fi
fail=0
for n in "${!pids[@]}"; do
  if wait "${pids[$n]}"; then echo "ok   $n"; else echo "FAIL $n (see $L/setup-$n.log)"; tail -5 "$L/setup-$n.log"; fail=1; fi
done
exit $fail
