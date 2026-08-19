#!/usr/bin/env bash
# Host smoke test for the vendored Box2D and the b2c C wrapper.
#
# NOT part of the game. This exists so that if the 3DS build misbehaves later, we
# already know whether the fault is in Box2D, in the wrapper, or in the console
# code — the same wrapper source is compiled here with a normal desktop compiler
# and made to do the one thing Phase 1 depends on: drop 200 boxes and have them
# land. Everything it produces lives under build-host/ and is git-ignorable.
#
# Usage:  bash external/box2d/smoke.sh     (from the project root, any bash)
set -e

here="$(cd "$(dirname "$0")" && pwd)"
root="$(cd "$here/../.." && pwd)"
out="$here/build-host"
mkdir -p "$out"

CXX=${CXX:-g++}
CXXFLAGS="-O2 -std=gnu++17 -fno-exceptions -fno-rtti -w -I$here/include -I$here/src -I$root/source"

echo "compiling box2d + wrapper for the host ..."
srcs=$(find "$here/src" -name '*.cpp')
$CXX $CXXFLAGS -c $srcs $root/source/phys/b2c.cpp
mv ./*.o "$out"/ 2>/dev/null || true

$CXX $CXXFLAGS -c "$here/smoke_main.cpp" -o "$out/smoke_main.o"
$CXX "$out"/*.o -o "$out/smoke.exe"

echo "running ..."
"$out/smoke.exe"
