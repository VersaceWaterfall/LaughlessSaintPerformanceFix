#!/bin/sh
# Builds dist/version.dll, tests/selftest.exe, tests/reuse_test.exe and tests/shadercache_test.exe with Zig's C++ compiler. ZIG = path to zig.
set -e
cd "$(dirname "$0")"
F="-target x86_64-windows-gnu -O2 -std=c++20 -fno-exceptions -fno-rtti -fno-threadsafe-statics -fno-sanitize=all -nostdlib++ -Wall -Wextra -Wno-missing-field-initializers -Wno-cast-function-type"
mkdir -p dist
rm -f dist/version.dll tests/selftest.exe tests/reuse_test.exe tests/shadercache_test.exe bench/version.dll  # a failed build must not leave an old file behind
"$ZIG" c++ $F -shared -s -o dist/version.dll src/*.cpp -luser32 &
"$ZIG" c++ $F -DLPF_SELFTEST -o tests/selftest.exe tests/selftest.cpp src/scan.cpp src/patch.cpp src/save_hooks.cpp src/save_parallel.cpp src/save_gather.cpp src/fix_quiet_free.cpp src/util.cpp -Wl,--image-base=0x7FF600000000 &
"$ZIG" c++ ${F%% -nostdlib++*} -Wall -Wextra -o tests/reuse_test.exe tests/reuse_test.cpp &
"$ZIG" c++ $F -municode -o tests/shadercache_test.exe tests/shadercache_test.cpp src/fix_shader_cache.cpp src/patch.cpp src/util.cpp &
[ "$1" = bench ] && { mkdir -p bench; "$ZIG" c++ $F -DLPF_BENCH -shared -s -o bench/version.dll src/*.cpp tests/ingame_bench.cpp -luser32; rm -f bench/*.lib bench/*.pdb; }
wait
rm -f dist/*.lib dist/*.pdb tests/*.pdb
cp src/LaughlessPerfFix.ini dist/
