#!/bin/sh
# Builds plugin.wasm, a WASI reactor, with zig cc or wasi-sdk's clang:
#   CC="zig cc" ./build.sh      or      CC=/opt/wasi-sdk/bin/clang ./build.sh
set -eu
cd "$(dirname "$0")"
CC=${CC:-"zig cc"}
TARGET=--target=wasm32-wasi
case "$CC" in *zig*) ;; *) TARGET=--target=wasm32-wasip1 ;; esac
$CC $TARGET -mexec-model=reactor -O2 -std=gnu99 -w \
  -DPAPERBYTE -DDOOMGENERIC_RESX=320 -DDOOMGENERIC_RESY=200 \
  -D_WASI_EMULATED_SIGNAL -D_WASI_EMULATED_PROCESS_CLOCKS \
  -Idoomgeneric doomgeneric/*.c paperbyte_doom.c \
  -lwasi-emulated-signal -lwasi-emulated-process-clocks \
  -Wl,--strip-all -Wl,-z,stack-size=1048576 \
  -o plugin.wasm
