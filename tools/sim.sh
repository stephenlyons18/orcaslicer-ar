#!/bin/bash
# The app on a simulated headset (sim/, tools/sim.py): the Android emulator on Windows runs the same arm64 APK a headset gets.
#   usage: tools/sim.sh setup            downloads the emulator and an Android 14 image (3 GB, once); needs WHPX on Windows
#          tools/sim.sh build            the simulated headset -> $ORCA_AR_HOME/sim/headset.apk
#          tools/sim.sh start | stop     the emulator, without a window
#          tools/sim.sh install [apk]    puts both on it (default dist/OrcaSlicer-AR.apk)
#          tools/sim.sh test [scenario]  runs tests/sim_scenarios.py; pictures in $ORCA_AR_HOME/sim/shots
set -euo pipefail
source "$(dirname "$0")/env.sh"
SIM=$ORCA_AR_HOME/sim; mkdir -p "$SIM"
WIN=${ORCA_AR_SIM_WIN:-$(wslpath "$(cd /mnt/c && cmd.exe /c 'echo %LOCALAPPDATA%' 2>/dev/null | tr -d '\r')")/orca-ar-sim}   # Windows programs need a Windows disk
PORT=5584; ADB_EXE=$WIN/sdk/platform-tools/adb.exe; adb() { "$ADB_EXE" -s emulator-$PORT "$@"; }
IMG=system-images/android-34/google_apis; DL=https://dl.google.com/android/repository

get() {   # <url> <sha1> <folder>
  [ -e "$3/.done" ] && return; mkdir -p "$3"; curl -fL --progress-bar -o "$SIM/dl.zip" "$1"; echo "$2  $SIM/dl.zip" | sha1sum -c --quiet
  unzip -q -o "$SIM/dl.zip" -d "$3"; rm "$SIM/dl.zip"; touch "$3/.done"
}
# No simulator runs. A list that did not come says nothing, so it counts as running. (Not piped into grep -q: that ends the list early, which pipefail takes for "not found".)
ended() { local all; all=$(tasklist.exe 2>/dev/null) || return 1; [[ $all == *System* && $all != *qemu-system* && $all != *emulator.exe* ]]; }
case ${1:?usage: tools/sim.sh setup|build|start|stop|install|test} in
  setup)
    get $DL/emulator-windows_x64-16970787.zip 7599293267e61ce67423f87848ff8219da09258b "$WIN/sdk/emu"; [ -e "$WIN/sdk/emulator" ] || mv "$WIN/sdk/emu/emulator" "$WIN/sdk/"
    get $DL/sys-img/google_apis/x86_64-34_r14.zip e0f6c9a0691aa27bd597d0deb1bcfdc943ac8ca7 "$WIN/sdk/$IMG"
    [ -e "$ADB_EXE" ] || { curl -fsSL -o "$SIM/pt.zip" $DL/platform-tools-latest-windows.zip; unzip -q -o "$SIM/pt.zip" -d "$WIN/sdk"; rm "$SIM/pt.zip"; }
    A=$WIN/avd/orcasim.avd; mkdir -p "$A" "$WIN/sdk/platforms"
    printf 'path=%s\ntarget=android-34\navd.ini.encoding=UTF-8\n' "$(wslpath -w "$A")" > "$WIN/avd/orcasim.ini"
    cat > "$A/config.ini" <<I
abi.type=x86_64
hw.cpu.arch=x86_64
hw.cpu.ncore=8
hw.ramSize=8192
vm.heapSize=512
disk.dataPartition.size=8G
hw.gpu.enabled=yes
hw.gpu.mode=host
hw.lcd.width=1280
hw.lcd.height=800
hw.lcd.density=240
hw.keyboard=yes
hw.audioInput=no
hw.audioOutput=no
hw.camera.back=none
hw.camera.front=none
image.sysdir.1=system-images\\android-34\\google_apis\\x86_64\\
tag.id=google_apis
PlayStore.enabled=no
fastboot.forceColdBoot=yes
I
    ;;
  build)
    N=$ANDROID_SDK_ROOT/ndk/29.0.14206865/toolchains/llvm/prebuilt/linux-x86_64/bin; BT=$ANDROID_SDK_ROOT/build-tools/34.0.0; J=$ANDROID_SDK_ROOT/platforms/android-34/android.jar
    B=$SIM/build; rm -rf "$B"; mkdir -p "$B/gen" "$B/apk/lib/arm64-v8a" "$B/classes"
    { echo 'static const char kControllerPaths[] = R"PATHS('; cat "$AR_REPO/tests/data/controller_paths.txt"; echo ')PATHS";'; } > "$B/gen/controller_paths.h"
    # nodelete: the loader lets go of a runtime when the app ends, and the control thread still waits in it
    "$N/aarch64-linux-android28-clang++" -std=c++17 -O2 -Wall -shared -fPIC -static-libstdc++ -Wl,--no-undefined -Wl,-z,nodelete -I"$B/gen" -I"$AR_REPO/third_party/openxr/include" \
      -o "$B/apk/lib/arm64-v8a/liborcasim.so" "$AR_REPO/sim/runtime.cpp" "$AR_REPO/native/xr/hands.cpp" -lEGL -lGLESv3 -llog
    "$JAVA_HOME/bin/javac" -nowarn -source 11 -target 11 -cp "$J" -d "$B/classes" "$AR_REPO/sim/RuntimeBroker.java" 2>&1 | grep -v '^warning\|^1 warning\|^[0-9]* warnings' || true
    "$BT/d8" --min-api 29 --lib "$J" --output "$B/apk" $(find "$B/classes" -name '*.class')
    "$BT/aapt2" link -I "$J" --manifest "$AR_REPO/sim/AndroidManifest.xml" -o "$B/base.apk"
    unzip -q -o "$B/base.apk" -d "$B/apk"
    (cd "$B/apk" && python3 -m zipfile -c "$B/all.apk" AndroidManifest.xml classes.dex lib); "$BT/zipalign" -f 4 "$B/all.apk" "$B/aligned.apk"
    [ -s "$ORCA_KEYSTORE" ] || keytool -genkeypair -keystore "$ORCA_KEYSTORE" -storepass android -keypass android -alias orcadebug -keyalg RSA -keysize 2048 -validity 10000 -dname "CN=OrcaSlicer AR debug"
    "$BT/apksigner" sign --ks "$ORCA_KEYSTORE" --ks-pass pass:android --out "$SIM/headset.apk" "$B/aligned.apk"; ls -l "$SIM/headset.apk" ;;
  start)
    # adb still tells of one that has just ended: it also has to be running
    if [ "$(adb get-state 2>/dev/null | tr -d '\r')" != device ] || ended; then
      # the window is off; the PC's graphics card draws. Started through cmd so that it outlives this shell.
      cat > "$WIN/start.cmd" <<'C'
@echo off
set ANDROID_SDK_ROOT=%~dp0sdk
set ANDROID_HOME=%~dp0sdk
set ANDROID_AVD_HOME=%~dp0avd
set ANDROID_EMULATOR_HOME=%~dp0home
if not exist "%~dp0home" mkdir "%~dp0home"
start "" /b "%~dp0sdk\emulator\emulator.exe" -avd orcasim -port 5584 -no-window -no-audio -no-boot-anim -no-snapshot -no-metrics -gpu host > "%~dp0emulator.log" 2>&1
C
      (cd "$WIN" && cmd.exe /c start.cmd </dev/null >/dev/null 2>&1) &
    fi
    timeout 300 bash -c "until [ \"\$('$ADB_EXE' -s emulator-$PORT shell getprop sys.boot_completed 2>/dev/null | tr -d '\r')\" = 1 ]; do sleep 2; done" || { tail -20 "$WIN/emulator.log"; echo "the emulator did not start" >&2; exit 1; }
    echo "emulator ready: Android $(adb shell getprop ro.build.version.release | tr -d '\r'), $(adb shell getprop ro.product.cpu.abilist | tr -d '\r')" ;;
  stop)
    adb emu kill      # and wait for its end: until then it holds its log, and a new one cannot start
    for i in $(seq 60); do ended && break; sleep 1; done; sleep 1 ;;
  install)
    APK=${2:-$AR_REPO/dist/OrcaSlicer-AR.apk}; cp "$APK" "$WIN/app.apk"; cp "$SIM/headset.apk" "$WIN/headset.apk"
    adb install -r "$(wslpath -w "$WIN/headset.apk")"; adb install -r -d "$(wslpath -w "$WIN/app.apk")" ;;
  adb) shift; adb "$@" ;;
  test) shift; exec python3 "$AR_REPO/tests/sim_scenarios.py" --adb "$ADB_EXE" --out "$SIM/shots" "$@" ;;
  *) echo "unknown command $1" >&2; exit 2 ;;
esac
