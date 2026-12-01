#!/usr/bin/env bash
set -euo pipefail

DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

clang++ \
  --target=wasm32 \
  -std=c++17 \
  -Oz \
  -nostdlib \
  -fno-exceptions \
  -fno-rtti \
  -Wl,--no-entry \
  -Wl,--export-dynamic \
  -Wl,--strip-all \
  -o "$DIR/cships.wasm" \
  "$DIR/cships_min.cpp"

echo "Zbudowano $DIR/cships.wasm ($(wc -c < "$DIR/cships.wasm") B)"
