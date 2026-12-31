#!/usr/bin/env bash
# =============================================================================
# build-nimbus-gn.sh — Build NimbusStreamServer inside WebRTC source tree
# =============================================================================
# Uses Google's GN/ninja build system to compile nimbus-stream-server.
# This eliminates the ABI mismatch that made CMake linking impossible.
#
# Verified against:
#   - GN reference: gn.googlesource.com/gn/+/main/docs/reference.md
#   - Ninja manual: ninja-build.org/manual.html
#   - WebRTC build instructions: webrtc.googlesource.com/src/+/main/docs/
#
# Prerequisites (already on VM):
#   - libwebrtc m132 built at WEBRTC_SRC
#   - SDK source at SDK_SOURCE
#   - CUDA toolkit, libevdev, pulse, X11, mbedtls installed
#
# Usage:
#   ./scripts/build-nimbus-gn.sh              # incremental build
#   ./scripts/build-nimbus-gn.sh --clean      # clean + rebuild
#   ./scripts/build-nimbus-gn.sh --deploy     # build + deploy
#   ./scripts/build-nimbus-gn.sh --all        # clean + build + deploy + restart
#
# MIT License — Copyright (c) 2025 NimbusPlay
# =============================================================================

set -euo pipefail

# ── Configuration ─────────────────────────────────────────────────────────────

WEBRTC_SRC="${WEBRTC_SRC:-/opt/nimbus-stream/third_party/webrtc-build/src}"
SDK_SOURCE="${SDK_SOURCE:-/opt/nimbus-stream-sdk/nimbus-stream-cpp}"
SYMLINK_NAME="nimbus_stream"
OUT_DIR="out/linux-x64-release"
TARGET="nimbus_stream:nimbus_stream_server"
DEPLOY_DIR="/opt/nimbus-agent"
DEPLOY_BINARY="nimbus-stream"

# ── Parse arguments ───────────────────────────────────────────────────────────

DO_CLEAN=false
DO_DEPLOY=false
DO_RESTART=false
JOBS=""

while [[ $# -gt 0 ]]; do
    case "$1" in
        --clean)   DO_CLEAN=true ;;
        --deploy)  DO_DEPLOY=true ;;
        --restart) DO_RESTART=true ;;
        --all)     DO_CLEAN=true; DO_DEPLOY=true; DO_RESTART=true ;;
        -j*)       JOBS="$1" ;;
        --jobs)    shift; JOBS="-j$1" ;;
        --help|-h)
            echo "Usage: $0 [--clean] [--deploy] [--restart] [--all] [-jN]"
            exit 0
            ;;
        *) echo "Unknown option: $1" >&2; exit 1 ;;
    esac
    shift
done

[[ -z "$JOBS" ]] && JOBS="-j$(nproc)"

# ── Helpers ───────────────────────────────────────────────────────────────────

log()  { printf '\033[1;36m[build]\033[0m %s\n' "$*"; }
err()  { printf '\033[1;31m[build] ERROR:\033[0m %s\n' "$*" >&2; exit 1; }

# ── Validate ──────────────────────────────────────────────────────────────────

[[ -d "$WEBRTC_SRC" ]] || err "WebRTC source not found: $WEBRTC_SRC"
[[ -d "$SDK_SOURCE" ]] || err "SDK source not found: $SDK_SOURCE"
[[ -f "$SDK_SOURCE/BUILD.gn" ]] || err "BUILD.gn not found in $SDK_SOURCE"

# Find GN and ninja (bundled with WebRTC checkout, fallback to system)
GN="${WEBRTC_SRC}/buildtools/linux64/gn"
NINJA="${WEBRTC_SRC}/third_party/ninja/ninja"
[[ -x "$GN" ]] || GN="$(command -v gn 2>/dev/null || true)"
[[ -x "$NINJA" ]] || NINJA="$(command -v ninja 2>/dev/null || true)"
[[ -n "$GN" && -x "$GN" ]] || err "gn not found"
[[ -n "$NINJA" && -x "$NINJA" ]] || err "ninja not found"

log "WebRTC: $WEBRTC_SRC"
log "SDK:    $SDK_SOURCE"
log "GN:     $GN"
log "Ninja:  $NINJA"

# ── Symlink SDK into WebRTC tree ─────────────────────────────────────────────

SYMLINK_PATH="$WEBRTC_SRC/$SYMLINK_NAME"

if [[ -L "$SYMLINK_PATH" ]]; then
    EXISTING="$(readlink -f "$SYMLINK_PATH")"
    SDK_REAL="$(readlink -f "$SDK_SOURCE")"
    if [[ "$EXISTING" != "$SDK_REAL" ]]; then
        rm -f "$SYMLINK_PATH"
        ln -s "$SDK_SOURCE" "$SYMLINK_PATH"
        log "Symlink updated -> $SDK_SOURCE"
    fi
elif [[ -e "$SYMLINK_PATH" ]]; then
    err "$SYMLINK_PATH exists but is not a symlink"
else
    ln -s "$SDK_SOURCE" "$SYMLINK_PATH"
    log "Symlink created: $SYMLINK_PATH -> $SDK_SOURCE"
fi

# ── Clean (optional) ─────────────────────────────────────────────────────────

if $DO_CLEAN; then
    log "Cleaning nimbus_stream objects..."
    rm -rf "$WEBRTC_SRC/$OUT_DIR/obj/$SYMLINK_NAME"
    rm -f "$WEBRTC_SRC/$OUT_DIR/nimbus_stream_server"
fi

# ── GN gen (if needed) ───────────────────────────────────────────────────────

BUILD_NINJA="$WEBRTC_SRC/$OUT_DIR/build.ninja"

NEEDS_GEN=false
if [[ ! -f "$BUILD_NINJA" ]]; then
    NEEDS_GEN=true
elif $DO_CLEAN; then
    NEEDS_GEN=true
elif [[ "$SDK_SOURCE/BUILD.gn" -nt "$BUILD_NINJA" ]]; then
    NEEDS_GEN=true
fi

if $NEEDS_GEN; then
    log "Running gn gen $OUT_DIR..."
    pushd "$WEBRTC_SRC" > /dev/null
    "$GN" gen "$OUT_DIR" --args='
        target_os="linux"
        target_cpu="x64"
        is_debug=false
        use_rtti=true
        use_custom_libcxx=false
        rtc_use_h264=true
        rtc_include_tests=false
        is_component_build=false
        treat_warnings_as_errors=false
        rtc_enable_protobuf=false
    '
    popd > /dev/null
fi

# ── Build ─────────────────────────────────────────────────────────────────────

log "Building $TARGET $JOBS..."
pushd "$WEBRTC_SRC" > /dev/null
"$NINJA" -C "$OUT_DIR" $JOBS "$TARGET"
popd > /dev/null

BINARY="$WEBRTC_SRC/$OUT_DIR/nimbus_stream_server"
[[ -f "$BINARY" ]] || err "Binary not found after build: $BINARY"

log "Build OK: $BINARY ($(du -h "$BINARY" | cut -f1))"

# ── Deploy (optional) ────────────────────────────────────────────────────────

if $DO_DEPLOY; then
    log "Deploying to $DEPLOY_DIR/$DEPLOY_BINARY..."
    mkdir -p "$DEPLOY_DIR"

    if systemctl is-active --quiet nimbus-stream.service 2>/dev/null; then
        systemctl stop nimbus-stream.service
        log "  Stopped nimbus-stream.service"
    fi

    cp -f "$BINARY" "$DEPLOY_DIR/$DEPLOY_BINARY"
    chmod +x "$DEPLOY_DIR/$DEPLOY_BINARY"
    log "  Deployed: $DEPLOY_DIR/$DEPLOY_BINARY"
fi

# ── Restart (optional) ───────────────────────────────────────────────────────

if $DO_RESTART; then
    log "Restarting nimbus-stream.service..."
    systemctl daemon-reload
    systemctl restart nimbus-stream.service
    sleep 2
    if systemctl is-active --quiet nimbus-stream.service; then
        log "  Service running"
    else
        log "  Service failed — check: journalctl -u nimbus-stream -n 20"
    fi
fi

# ── Done ──────────────────────────────────────────────────────────────────────

log ""
log "Done. Binary: $BINARY"
