#!/bin/bash
# build_pc_linux.sh - Build the Animal Crossing PC port on Linux (32-bit, i686)
# Run from a terminal on a Linux machine (x86 or x86_64)
#
# The game must be built as a 32-bit program. Prerequisites:
#   Debian/Ubuntu (64-bit):
#     sudo dpkg --add-architecture i386 && sudo apt update
#     sudo apt install gcc-multilib g++-multilib cmake ninja-build libsdl2-dev:i386 libgl-dev:i386
#   Fedora:
#     sudo dnf install gcc gcc-c++ glibc-devel.i686 libstdc++-devel.i686 libstdc++-static.i686 \
#         cmake ninja-build SDL2-devel.i686 mesa-libGL-devel.i686
# Or build in Docker without installing any of this: pc/tools/linux/docker_build.sh
#
# Usage:
#   1. ./build_pc_linux.sh
#   2. Place your disc image (.ciso/.iso/.gcm) in pc/build-linux32/bin/rom/
#   3. pc/build-linux32/bin/AnimalCrossing

set -e

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
BUILD_DIR="$SCRIPT_DIR/pc/build-linux32"
BIN_DIR="$BUILD_DIR/bin"

# --- CMake configure ---
mkdir -p "$BUILD_DIR"
cd "$BUILD_DIR"

# Configure until it has produced build files: a failed configure leaves only
# CMakeCache.txt, and runs again with the generator it recorded.
if [ ! -f build.ninja ] && [ ! -f Makefile ]; then
    GENERATOR="$(sed -n 's/^CMAKE_GENERATOR:INTERNAL=//p' CMakeCache.txt 2> /dev/null || true)"
    if [ -z "$GENERATOR" ]; then
        if command -v ninja > /dev/null 2>&1; then
            GENERATOR="Ninja"
        else
            GENERATOR="Unix Makefiles"
        fi
    fi
    echo "=== Configuring CMake ($GENERATOR, 32-bit) ==="
    cmake .. -G "$GENERATOR" -DCMAKE_TOOLCHAIN_FILE=../cmake/Toolchain-linux32.cmake
fi
echo "=== Building PC port ==="
cmake --build . --parallel "$(nproc)"

# --- Create runtime directories ---
mkdir -p "$BIN_DIR/rom"
mkdir -p "$BIN_DIR/texture_pack"
mkdir -p "$BIN_DIR/save"

echo ""
echo "=== Build complete! ==="
echo ""
echo "Place your Animal Crossing disc image (.ciso/.iso/.gcm) in:"
echo "  pc/build-linux32/bin/rom/"
echo ""
echo "Run: pc/build-linux32/bin/AnimalCrossing"
