#!/usr/bin/env bash
#
# Reproducible enterprise Linux build for the gateway-enabled WebRTC worker.
# The golden-image pipeline must consume the resulting ELF artifact; direct-mode
# builds are not production artifacts.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${BUILD_DIR:-${ROOT}/build-enterprise}"
BUILD_TYPE="${BUILD_TYPE:-Release}"

if [[ -z "${VCPKG_ROOT:-}" || ! -f "${VCPKG_ROOT}/scripts/buildsystems/vcpkg.cmake" ]]; then
  echo "VCPKG_ROOT with a valid CMake toolchain is required." >&2
  echo "Install the manifest dependencies: jsoncpp, ixwebsocket, opus, fdk-aac." >&2
  exit 1
fi

for package in \
  gstreamer-1.0 \
  gstreamer-app-1.0 \
  gstreamer-sdp-1.0 \
  gstreamer-webrtc-1.0 \
  gstreamer-rtp-1.0
do
  if ! pkg-config --exists "${package}"; then
    echo "Missing required GStreamer development package: ${package}" >&2
    exit 1
  fi
done

cmake -S "${ROOT}" -B "${BUILD_DIR}" -G Ninja \
  -DCMAKE_BUILD_TYPE="${BUILD_TYPE}" \
  -DCMAKE_TOOLCHAIN_FILE="${VCPKG_ROOT}/scripts/buildsystems/vcpkg.cmake" \
  -DNSDK_ENABLE_CENTRAL_SIGNALING=ON \
  -DNSDK_HAS_CUDA=ON

cmake --build "${BUILD_DIR}" --target NimbusStreamServer --parallel

ARTIFACT="${BUILD_DIR}/bin/NimbusStreamServer"
if [[ ! -x "${ARTIFACT}" ]]; then
  # Some generators preserve the sample subdirectory.
  ARTIFACT="${BUILD_DIR}/samples/NimbusStreamServer/NimbusStreamServer"
fi
if [[ ! -x "${ARTIFACT}" ]]; then
  echo "NimbusStreamServer artifact was not produced." >&2
  exit 1
fi

file "${ARTIFACT}"
sha256sum "${ARTIFACT}"
echo "NIMBUS_STREAM_ARTIFACT=${ARTIFACT}"
