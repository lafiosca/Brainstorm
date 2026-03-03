#!/usr/bin/env bash
# Build brainstorm.c as a universal macOS dylib (arm64 + x86_64).
# Requires Xcode Command Line Tools: xcode-select --install
#
# Usage:
#   cd native && ./build.sh
#
# Output: brainstorm.dylib (placed in the Brainstorm mod directory)

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SRC="$SCRIPT_DIR/brainstorm.c"
OUT_DIR="$SCRIPT_DIR/.."   # mod root, next to Brainstorm.lua
OUT="$OUT_DIR/brainstorm.dylib"

CFLAGS="-O2 -fPIC -Wall -Wextra -std=c11 -lm"

echo "Building arm64..."
clang $CFLAGS -arch arm64  -dynamiclib -o "$SCRIPT_DIR/brainstorm_arm64.dylib"  "$SRC"

echo "Building x86_64..."
clang $CFLAGS -arch x86_64 -dynamiclib -o "$SCRIPT_DIR/brainstorm_x86_64.dylib" "$SRC"

echo "Creating universal binary..."
lipo -create \
    "$SCRIPT_DIR/brainstorm_arm64.dylib" \
    "$SCRIPT_DIR/brainstorm_x86_64.dylib" \
    -output "$OUT"

# Clean up arch-specific intermediates
rm "$SCRIPT_DIR/brainstorm_arm64.dylib" "$SCRIPT_DIR/brainstorm_x86_64.dylib"

echo "Done: $OUT"
file "$OUT"
