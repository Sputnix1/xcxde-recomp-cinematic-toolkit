#!/bin/sh
# Builds the toolkit on Linux into a game folder that XCX-Setup made, and installs it there (cinematic/docs/building.md).
#
#   sh cinematic/tools/build-linux.sh <XCX-Setup folder> <game folder> [more tools/dev_build.py options]
#
# The setup release's clang and Python build it, but against this system's C++ library (the release's sysroot has no
# C++ headers, so tools/dev_build.py --setup cannot compile the runtime's C++ on Linux), with SDL and Vulkan headers new
# enough for this code: XCX_SDL3_INCLUDE and XCX_VULKAN_INCLUDE name them (default: toolchain/sdl3/include and
# toolchain/vulkan-headers/include in this checkout). It links against the game folder's own libSDL3.so.0.
set -e
[ $# -ge 2 ] || { echo "usage: sh cinematic/tools/build-linux.sh <XCX-Setup folder> <game folder> [dev_build options]" >&2; exit 2; }
SETUP="$(cd "$1" && pwd)"
GAME="$(cd "$2" && pwd)"
shift 2
HERE="$(cd "$(dirname "$0")/../.." && pwd)"
SDL_INC="${XCX_SDL3_INCLUDE:-$HERE/toolchain/sdl3/include}"
VK_INC="${XCX_VULKAN_INCLUDE:-$HERE/toolchain/vulkan-headers/include}"
for f in "$SETUP/llvm/bin/clang" "$SETUP/python/bin/python3" "$SDL_INC/SDL3/SDL_version.h" \
         "$VK_INC/vulkan/vulkan_core.h" "$GAME/libSDL3.so.0"; do
    [ -e "$f" ] || { echo "build-linux.sh: missing $f (see cinematic/docs/building.md)" >&2; exit 1; }
done
LIB="$HERE/build/sdl3-link"   # libSDL3.so for the linker, pointing at the game folder's copy
mkdir -p "$LIB"
ln -sf "$GAME/libSDL3.so.0" "$LIB/libSDL3.so"
export PATH="$SETUP/llvm/bin:$PATH"
export CPATH="$VK_INC:$SDL_INC"
export LIBRARY_PATH="$LIB"
cd "$HERE"
exec "$SETUP/python/bin/python3" tools/dev_build.py --game "$GAME" --install "$@"
