#!/bin/bash
# The Bambu client against a fake printer on this computer. usage: tests/bambu.sh <folder for the binary>
set -euo pipefail
cd "$(dirname "$0")/.."; out=$1; mkdir -p "$out/printer"
"${CXX:-g++}" -std=c++17 -O1 -Wall -Wextra -Werror -fsanitize=address,undefined -isystem third_party -o "$out/bambu" tests/bambu_test.cpp native/printer/bambu.cpp -lssl -lcrypto -lpthread
python3 tests/fake_printer.py "$out/printer" > "$out/ports" < /dev/null & fake=$!
trap 'kill $fake 2>/dev/null || true' EXIT
for _ in $(seq 100); do [ -s "$out/ports" ] && break; sleep 0.1; done
read -r mqtt ftps control camera video < "$out/ports"
timeout 240 "$out/bambu" "$mqtt" "$ftps" "$control" "$out/printer/ca.pem" "$out" "$camera" tests/data/camera.jpg "$video" tests/data/camera.h264
