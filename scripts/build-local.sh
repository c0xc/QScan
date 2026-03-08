#!/bin/bash
# Local development build (minimal, no container)
# Variant: GStreamer OFF, QPDF OFF, OpenCV OFF
# Output directory: build/local/
#
# For GStreamer/QPDF/OpenCV, use container builds (build.sh, build-gst.sh)

cd "$(dirname "$0")/.."
rm -rf build/local
mkdir -p build/local
cd build/local

# Minimal build - deps disabled because local system may not have them
cmake ../.. -DQSCAN_ENABLE_GSTREAMER=OFF -DQSCAN_ENABLE_QPDF=OFF
make -j$(nproc)

echo "Build successful!"
echo "Binary is in: build/local/qscan"
