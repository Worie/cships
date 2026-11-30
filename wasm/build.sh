#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
OUT_DIR="$ROOT_DIR/web"

mkdir -p "$OUT_DIR"

# Compile C++ directly to a standalone WebAssembly module using Clang + wasm-ld.
# Flags explained:
#   --target=wasm32      Compile for 32-bit WebAssembly
#   -Oz                  Optimize aggressively for minimal .wasm download size
#   -nostdlib            No C/C++ standard library runtime bloat
#   -fno-exceptions      Disable C++ exceptions (not needed, keeps binary tiny)
#   -fno-rtti            Disable runtime type info (not needed)
#   -Wl,--no-entry       Library module (JS calls init(), not main())
#   -Wl,--export-dynamic Export functions marked WASM_EXPORT
#   -Wl,--gc-sections    Drop unused sections
#   -Wl,--strip-all      Strip debug symbols for minimal download size
clang++ \
  --target=wasm32 \
  -std=c++17 \
  -Oz \
  -ffunction-sections \
  -fdata-sections \
  -Wall -Wextra -Werror \
  -nostdlib \
  -fno-exceptions \
  -fno-rtti \
  -Wl,--no-entry \
  -Wl,--export-dynamic \
  -Wl,--gc-sections \
  -Wl,--strip-all \
  -o "$OUT_DIR/cships.wasm" \
  "$SCRIPT_DIR/cships_wasm.cpp"

SIZE=$(wc -c < "$OUT_DIR/cships.wasm")
echo "Built $OUT_DIR/cships.wasm ($SIZE bytes)"
