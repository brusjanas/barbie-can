#!/bin/sh
# Builds the preview module host/barbiecan.wasm from the engine's own source (no Blackfin toolchain needed).
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"   # the open-field checkout this folder (barbie-can/) was copied into
clang++ --target=wasm32 -O2 -std=c++17 -nostdlib -ffreestanding -fno-exceptions -fno-rtti -fno-threadsafe-statics \
  -Wall -Wno-unused-function -I"$ROOT/module" -I"$HERE/.." -c "$HERE/harness.cpp" -o "$HERE/barbiecan.o"
python3 -I "$HERE/wasm_link.py" "$HERE/barbiecan.o" "$HERE/barbiecan.wasm" \
  hb_set_param hb_get_param hb_set_more hb_get_more hb_out hb_fb hb_render hb_frame hb_input hb_reference hb_snags hb_dip hb_drops
rm -f "$HERE/barbiecan.o"
