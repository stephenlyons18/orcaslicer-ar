#!/bin/bash
# Host tests (no headset, no engine): seconds. usage: tests/run.sh
set -euo pipefail
cd "$(dirname "$0")/.."
out=$(mktemp -d); trap 'rm -rf "$out"' EXIT
g++ -std=c++17 -O1 -Wall -Wextra -Werror -fsanitize=address,undefined -o "$out/grab" tests/grab_test.cpp native/ar/grab.cpp
"$out/grab"
