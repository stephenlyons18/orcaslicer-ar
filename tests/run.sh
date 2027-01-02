#!/bin/bash
# Host tests (no headset, no engine), side by side: seconds. usage: tests/run.sh
set -euo pipefail
cd "$(dirname "$0")/.."
out=$(mktemp -d); trap 'rm -rf "$out"' EXIT
CXX=(g++ -std=c++17 -O1 -Wall -Wextra -Werror -fsanitize=address,undefined)
{ "${CXX[@]}" -o "$out/grab" tests/grab_test.cpp native/ar/grab.cpp && "$out/grab"; } > "$out/grab.log" 2>&1 & grab=$!
{ "${CXX[@]}" -Ithird_party/openxr/include -o "$out/device" tests/device_test.cpp && "$out/device" tests/data/controller_paths.txt; } > "$out/device.log" 2>&1 & device=$!
{ "${CXX[@]}" -o "$out/keyboard" tests/keyboard_test.cpp && "$out/keyboard"; } > "$out/keyboard.log" 2>&1 & keyboard=$!
{ "${CXX[@]}" -o "$out/hold" tests/hold_test.cpp native/xr/hands.cpp && "$out/hold"; } > "$out/hold.log" 2>&1 & hold=$!
{ "${CXX[@]}" -o "$out/hints" tests/hints_test.cpp native/xr/hands.cpp && "$out/hints"; } > "$out/hints.log" 2>&1 & hints=$!
{ "${CXX[@]}" -o "$out/rtsp" tests/rtsp_test.cpp -lcrypto && "$out/rtsp" tests/data/camera.h264; } > "$out/rtsp.log" 2>&1 & rtsp=$!
{ "${CXX[@]}" -pthread -o "$out/shell" tests/shell_test.cpp && "$out/shell"; } > "$out/shell.log" 2>&1 & shell=$!
tests/bambu.sh "$out" > "$out/bambu.log" 2>&1 & bambu=$!
fail=0
for t in grab hold hints device keyboard rtsp shell bambu; do wait "${!t}" || fail=1; sed "s/^/$t: /" "$out/$t.log"; done
exit $fail
