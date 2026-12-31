#!/bin/bash
# NimbusStream Enterprise Build Script
# Handles: toolchain detection, libc++ setup, clean build with Clang
# Target: RHEL 8 with Clang 21 + Shiguredo libwebrtc m149 (libc++ ABI)
#
# Usage: sudo bash /opt/nimbus-stream-cpp/scripts/build-enterprise.sh

set -e
export PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin:/usr/local/cuda/bin

echo "=== NimbusStream Enterprise Build ==="
echo ""

# Clean stale artifacts from previous failed attempts
rm -rf /opt/llvm-libcxx 2>/dev/null || true

# Step 1: Verify system state
echo "[1/6] Verifying system state..."
echo "  OS: $(cat /etc/redhat-release 2>/dev/null || echo 'unknown')"
echo "  Clang: $(clang++ --version 2>&1 | head -1)"
echo "  CUDA: $(nvcc --version 2>&1 | grep release | awk '{print $6}' || echo 'not found')"
echo "  libwebrtc: $(ls /opt/libwebrtc/linux-x64/lib/libwebrtc_full.a 2>/dev/null && echo 'found' || echo 'NOT FOUND')"

# Step 2: Find or install libc++ headers
echo ""
echo "[2/6] Checking libc++ headers..."
LIBCXX_INCLUDE=""

# Check Shiguredo package first (it bundles libc++ headers)
if [ -d "/opt/libwebrtc/linux-x64/webrtc/include/third_party/libc++/src/include" ]; then
    LIBCXX_INCLUDE="/opt/libwebrtc/linux-x64/webrtc/include/third_party/libc++/src/include"
    echo "  Found libc++ headers in Shiguredo package: $LIBCXX_INCLUDE"
fi

# Check LLVM's bundled libc++ (Clang 21 ships with it)
if [ -z "$LIBCXX_INCLUDE" ]; then
    CLANG_RESOURCE=$(clang++ -print-resource-dir 2>/dev/null)
    CLANG_BASE=$(dirname $(dirname "$CLANG_RESOURCE"))
    if [ -f "$CLANG_BASE/include/c++/v1/cstdint" ]; then
        LIBCXX_INCLUDE="$CLANG_BASE/include/c++/v1"
        echo "  Found libc++ headers in Clang install: $LIBCXX_INCLUDE"
    fi
fi

# Check standard locations
if [ -z "$LIBCXX_INCLUDE" ]; then
    for dir in /usr/include/c++/v1 /usr/local/include/c++/v1 /usr/lib/llvm-*/include/c++/v1; do
        if [ -f "$dir/cstdint" ]; then
            LIBCXX_INCLUDE="$dir"
            echo "  Found libc++ headers at: $LIBCXX_INCLUDE"
            break
        fi
    done
fi

# Find via locate/find as last resort
if [ -z "$LIBCXX_INCLUDE" ]; then
    FOUND=$(find / -path '*/c++/v1/cstdint' 2>/dev/null | head -1)
    if [ -n "$FOUND" ]; then
        LIBCXX_INCLUDE=$(dirname "$FOUND")
        echo "  Found libc++ headers via search: $LIBCXX_INCLUDE"
    fi
fi

if [ -z "$LIBCXX_INCLUDE" ]; then
    echo "  ERROR: libc++ headers not found anywhere on system."
    echo "  Fetching from LLVM official release (matching Clang 21)..."
    
    # Download libc++ headers from LLVM GitHub releases
    # Clang 21.1.8 corresponds to LLVM 21.x
    LIBCXX_DIR="/opt/llvm-libcxx"
    if [ ! -f "$LIBCXX_DIR/include/c++/v1/cstdint" ]; then
        mkdir -p "$LIBCXX_DIR"
        cd /tmp
        # Use the Shiguredo approach: extract headers from their webrtc package
        # The headers are at: /opt/libwebrtc/linux-x64/include/third_party/libc++/src/include/
        if [ -f "/opt/libwebrtc/linux-x64/include/buildtools/third_party/libc++/trunk/include/cstdint" ]; then
            LIBCXX_INCLUDE="/opt/libwebrtc/linux-x64/include/buildtools/third_party/libc++/trunk/include"
            echo "  Found in Shiguredo buildtools: $LIBCXX_INCLUDE"
        elif [ -f "/opt/libwebrtc/linux-x64/include/third_party/libc++/src/include/cstdint" ]; then
            LIBCXX_INCLUDE="/opt/libwebrtc/linux-x64/include/third_party/libc++/src/include"
            echo "  Found in Shiguredo third_party: $LIBCXX_INCLUDE"
        else
            # Last resort: find any cstdint in the libwebrtc tree
            FOUND=$(find /opt/libwebrtc -name 'cstdint' -path '*libc++*' 2>/dev/null | head -1)
            if [ -n "$FOUND" ]; then
                LIBCXX_INCLUDE=$(dirname "$FOUND")
                echo "  Found libc++ in libwebrtc tree: $LIBCXX_INCLUDE"
            else
                # Download from LLVM GitHub
                echo "  Downloading libc++ headers from LLVM..."
                curl -sL "https://github.com/llvm/llvm-project/releases/download/llvmorg-18.1.8/libcxx-18.1.8.src.tar.xz" | \
                    tar -xJ -C "$LIBCXX_DIR" --strip-components=1 2>/dev/null || true
                if [ -f "$LIBCXX_DIR/include/cstdint" ]; then
                    LIBCXX_INCLUDE="$LIBCXX_DIR/include"
                    echo "  Downloaded libc++ 18.1.8 headers to: $LIBCXX_INCLUDE"
                else
                    echo "  FATAL: Cannot obtain libc++ headers."
                    exit 1
                fi
            fi
        fi
    else
        LIBCXX_INCLUDE="$LIBCXX_DIR/include/c++/v1"
    fi
fi

# Step 3: Install missing system dependencies
echo ""
echo "[3/6] Checking system dependencies..."
for lib in libXcursor-devel libXrandr-devel libXfixes-devel libXtst-devel; do
    rpm -q ${lib%.devel*} >/dev/null 2>&1 || dnf install -y $lib 2>/dev/null || true
done

# Step 4: Configure CMake with proper toolchain
echo ""
echo "[4/6] Configuring CMake with Clang + libc++..."
cd /opt/nimbus-stream-cpp
rm -rf build && mkdir build && cd build

# The key: tell Clang where libc++ headers are via -isystem
# and use -stdlib=libc++ for the standard library
cmake .. \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_CXX_COMPILER=clang++ \
    -DCMAKE_C_COMPILER=clang \
    -DCMAKE_CXX_FLAGS="-stdlib=libc++ -Wall -Wextra -Wno-unknown-pragmas -Wno-reorder -Wno-unused -Wno-unused-parameter -Wno-switch -Wno-sign-compare -Wno-missing-field-initializers -Wno-overloaded-virtual -Wno-deprecated-declarations -Wno-type-limits -Wno-uninitialized" \
    -DCMAKE_EXE_LINKER_FLAGS="-stdlib=libc++ -L/opt/libwebrtc/linux-x64/webrtc/lib" \
    2>&1 | tail -15

echo ""
echo "[5/6] Building..."
cmake --build . -j$(nproc) 2>&1 | tee /tmp/nimbus-build.log | tail -20

BUILD_EXIT=${PIPESTATUS[0]}

echo ""
echo "[6/6] Build result..."
if [ $BUILD_EXIT -eq 0 ]; then
    echo "  SUCCESS: Build completed."
    echo "  Binaries:"
    ls -la bin/ 2>/dev/null
    echo ""
    echo "  Library:"
    ls -la lib/libnsdk.a 2>/dev/null
else
    echo "  FAILED: Build had errors."
    echo "  Error summary:"
    grep -c 'error:' /tmp/nimbus-build.log && echo " total errors"
    echo "  First 5 errors:"
    grep 'error:' /tmp/nimbus-build.log | head -5
fi

exit $BUILD_EXIT
