#!/bin/sh
# Builds the test rig: the fix's own sources + tests/rig, as one version.dll. Usage: ZIG=... sh tests/rig/build.sh [output folder]
# Never install this one; run.ps1 copies it into the test game.
set -e
cd "$(dirname "$0")/../.."
OUT="${1:-tests/rig/out}"
F="-target x86_64-windows-gnu -O2 -std=c++20 -fno-exceptions -fno-rtti -fno-threadsafe-statics -fno-sanitize=all -nostdlib++ -Wall -Wextra -Wno-missing-field-initializers -Wno-cast-function-type"
mkdir -p "$OUT"
rm -f "$OUT/version.dll"
"$ZIG" c++ $F -DLPF_RIG -shared -s -o "$OUT/version.dll" src/*.cpp tests/rig/*.cpp -luser32 -lgdi32 -lwinmm
rm -f "$OUT"/*.lib "$OUT"/*.pdb
ls -la "$OUT/version.dll"
