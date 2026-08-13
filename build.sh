#!/bin/bash
# Build script for Citi Defense
# Run this after Retro68 toolchain is built

RETRO68_BUILD=~/Retro68-build
TOOLCHAIN_FILE="$RETRO68_BUILD/toolchain/m68k-apple-macos/cmake/retro68.toolchain.cmake"

# Check if toolchain exists
if [ ! -f "$TOOLCHAIN_FILE" ]; then
    echo "Error: Retro68 toolchain not found at $TOOLCHAIN_FILE"
    echo "Make sure you've built Retro68 first."
    exit 1
fi

# The sprite blobs and src/generated.h are committed; regenerate them with
# tools/mkassets.py after changing anything in temp/ or guide/.

# Create build directory
mkdir -p build
cd build

# Configure with CMake
cmake .. -DCMAKE_TOOLCHAIN_FILE="$TOOLCHAIN_FILE"

# Build
make

echo ""
echo "Build complete!"
echo "Output files are in: $(pwd)"
echo ""
echo "Look for:"
echo "  - CitiDefense.dsk  (disk image for Mini vMac)"
echo "  - CitiDefense.bin  (MacBinary format)"

# Copy disk image to Windows Mini vMac directory
MINIVMAC_DIR="/mnt/c/Users/oppen/Desktop/MacEmulator"
if [ -d "$MINIVMAC_DIR" ] && [ -f "CitiDefense.dsk" ]; then
    cp -f CitiDefense.dsk "$MINIVMAC_DIR/CitiDefense.dsk"
    echo ""
    echo "Copied CitiDefense.dsk to $MINIVMAC_DIR"
fi
