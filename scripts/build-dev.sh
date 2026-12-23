#!/bin/bash
# Dev build, native binary, minimal dependencies.
# no (libtiff.so.5, libopencv*.so.3.4, libqpdf.so.18)
# Output: build/dev/qscan
#

set -euo pipefail
cd "$(dirname "$0")/.."

OCI_ENGINE="${OCI_ENGINE:-podman}"
IMAGE="${QSCAN_IMAGE:-qscan-qt610-rocky8}"
PROJECT_DIR="$PWD"

# A cache from another build image pins that image's compiler path and version
CACHED_COMPILER=$(sed -n -E 's/^CMAKE_CXX_COMPILER:(FILEPATH|STRING)=//p' build/dev/CMakeCache.txt 2>/dev/null || true)
if [ -n "$CACHED_COMPILER" ] && ! "$OCI_ENGINE" run --rm "$IMAGE" bash -c '
    cached="$1"
    [ -x "$cached" ] || exit 1
    [ "$("$cached" --version 2>/dev/null | head -1)" = "$(c++ --version 2>/dev/null | head -1)" ]
' _ "$CACHED_COMPILER"; then
    echo "build/dev: cached compiler $CACHED_COMPILER does not match $IMAGE, recreating the build dir"
    rm -rf build/dev
fi

mkdir -p build/dev

"$OCI_ENGINE" run --rm \
    -v "$PROJECT_DIR:/workspace:Z" \
    -w /workspace \
    "$IMAGE" \
    bash -c '
        cmake -S . -B build/dev \
            -DQSCAN_ENABLE_GSTREAMER=ON \
            -DQSCAN_ENABLE_QPDF=OFF \
            -DQSCAN_ENABLE_OPENCV=OFF \
            -DQSCAN_ENABLE_TIFF=OFF \
            -DQSCAN_ENABLE_MOBILE_SOURCE=ON &&
        cmake --build build/dev -j"$(nproc)"
    '

echo "Binary is in: $PROJECT_DIR/build/dev/qscan"
