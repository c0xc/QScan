#!/bin/bash
# Build script for QScan using container with Qt6 webcam backend (QtCamera)
# Variant: GStreamer OFF, QPDF OFF, OpenCV OFF (minimal)
# Output directory: build/minimal/
#
# Usage: ./scripts/build-qt6.sh [--rebuild-container]

set -e

OCI_ENGINE="${OCI_ENGINE:-podman}"
# BASE_IMAGE="${BASE_IMAGE:-qt-6.10.1-fedora}"
BASE_IMAGE="${BASE_IMAGE:-qt-6.10.1-rocky8}"
BUILD_IMAGE="qscan-fedora-36"
# BUILD_IMAGE="qscan-rocky8-qt6"

CMAKE_FLAGS=(
    -DQSCAN_ENABLE_GSTREAMER=OFF
    -DQSCAN_ENABLE_QPDF=OFF
    -DQSCAN_ENABLE_OPENCV=OFF
    -DQSCAN_ENABLE_TIFF=OFF
)

#TODO: share this mobile switch with build.sh.
if [ "${QSCAN_MOBILE:-0}" = "1" ] || [ -f ".enable-mobile-source" ]; then
    CMAKE_FLAGS+=(-DQSCAN_ENABLE_MOBILE_SOURCE=ON)
    echo "Mobile source: ENABLED"
fi

REBUILD_CONTAINER=false
ENABLE_TIFF=false

for arg in "$@"; do
    case $arg in
        --rebuild-container)
            REBUILD_CONTAINER=true
            shift
            ;;
        --with-tiff)
            ENABLE_TIFF=true
            shift
            ;;
    esac
done

if [ "$ENABLE_TIFF" = true ]; then
    for i in "${!CMAKE_FLAGS[@]}"; do
        if [[ "${CMAKE_FLAGS[$i]}" == -DQSCAN_ENABLE_TIFF=* ]]; then
            CMAKE_FLAGS[$i]='-DQSCAN_ENABLE_TIFF=ON'
        fi
    done
fi

if ! command -v "$OCI_ENGINE" &> /dev/null; then
    echo "Error: $OCI_ENGINE is not installed"
    exit 1
fi

if [ "$REBUILD_CONTAINER" = true ]; then
    echo "Forcing rebuild of container image '$BUILD_IMAGE'..."
    "$OCI_ENGINE" rmi -f "$BUILD_IMAGE" 2>/dev/null || true
fi

if ! "$OCI_ENGINE" image exists "$BUILD_IMAGE"; then
    echo "Build image '$BUILD_IMAGE' not found. Creating it from '$BASE_IMAGE'..."

    SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
    PROJECT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"

    "$OCI_ENGINE" build \
        --build-arg BASE_IMAGE="$BASE_IMAGE" \
        -t "$BUILD_IMAGE" \
        -f "$SCRIPT_DIR/Dockerfile" \
        --cgroup-manager=cgroupfs \
        "$PROJECT_DIR"
fi

echo "Building QScan in container: $BUILD_IMAGE"
echo "  - QSCAN_ENABLE_GSTREAMER=OFF"
echo "  - QSCAN_ENABLE_QPDF=OFF"
echo "  - QSCAN_ENABLE_OPENCV=OFF"
if [ "$ENABLE_TIFF" = true ]; then
    echo "  - QSCAN_ENABLE_TIFF=ON"
else
    echo "  - QSCAN_ENABLE_TIFF=OFF"
fi

PROJECT_DIR=$(pwd)
BUILD_DIR="$PROJECT_DIR/build/minimal"

mkdir -p "$BUILD_DIR"

"$OCI_ENGINE" run --rm \
    -v "$PROJECT_DIR:/workspace:Z" \
    -w /workspace \
    "$BUILD_IMAGE" \
    bash -c "
        rm -rf build/minimal && \
        mkdir -p build/minimal && \
        cd build/minimal && \
        cmake ../.. ${CMAKE_FLAGS[*]} && \
        make -j\$(nproc)
    "

echo "Build successful!"
echo "Binary is in: $BUILD_DIR/qscan"
