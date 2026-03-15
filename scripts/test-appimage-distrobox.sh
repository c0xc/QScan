#!/bin/bash
# Test AppImage startup on older distros via distrobox
# Tests runtime compatibility by running self-check and headless startup probe
#
# Usage: ./scripts/test-appimage-distrobox.sh [APPIMAGE] [DISTRO]
#   APPIMAGE: Path to AppImage file (default: build/full/QScan-x86_64.AppImage)
#   DISTRO: Container image (default: ubuntu:20.04)
#
# Examples:
#   ./scripts/test-appimage-distrobox.sh
#   ./scripts/test-appimage-distrobox.sh build/full/QScan*.AppImage fedora:36

set -e

APPIMAGE="${1:-build/full/QScan-x86_64.AppImage}"
DISTRO="${2:-ubuntu:20.04}"
CONTAINER_NAME="qscan-test-$(echo "$DISTRO" | tr ':/' '-')"
CONTAINER_APPIMAGE_DIR="/tmp/qscan-appimage-test"
CONTAINER_APPIMAGE="$CONTAINER_APPIMAGE_DIR/$(basename "$APPIMAGE")"
APPIMAGE_ABS="$(readlink -f "$APPIMAGE")"
HOST_APPIMAGE_IN_CONTAINER="/run/host$APPIMAGE_ABS"

# Validate AppImage exists
if [ ! -f "$APPIMAGE" ]; then
    echo "Error: AppImage not found at: $APPIMAGE"
    exit 1
fi

# Check if distrobox is available
if ! command -v distrobox &> /dev/null; then
    echo "Error: distrobox is not installed"
    echo "Install with: sudo dnf install distrobox  (or apt/pacman)"
    exit 1
fi

# Create/start container if needed
if ! distrobox list | grep -q "$CONTAINER_NAME"; then
    echo "Creating $DISTRO test container..."
    distrobox create --name "$CONTAINER_NAME" --image "$DISTRO"
fi

# Copy AppImage into the container FS so we avoid noexec/permission issues on host mounts
echo "Preparing AppImage inside container..."
distrobox enter "$CONTAINER_NAME" -- bash -lc "
set -e
mkdir -p '$CONTAINER_APPIMAGE_DIR'
cp '$HOST_APPIMAGE_IN_CONTAINER' '$CONTAINER_APPIMAGE'
chmod +x '$CONTAINER_APPIMAGE'
"

echo "========================================"
echo "Testing AppImage: $(basename "$APPIMAGE")"
echo "Distro: $DISTRO"
echo "Container: $CONTAINER_NAME"
echo "Container AppImage: $CONTAINER_APPIMAGE"
echo "========================================"
echo ""

# Test 1: Self-check (validates scanner/camera enumeration)
echo "Test 1: Running --self-check --quick..."
if distrobox enter "$CONTAINER_NAME" -- env APPIMAGE_EXTRACT_AND_RUN=1 "$CONTAINER_APPIMAGE" --self-check --quick; then
    SELFCHECK_EXIT=0
    SELFCHECK_STATUS="PASS"
else
    SELFCHECK_EXIT=$?
    SELFCHECK_STATUS="FAIL"
fi
echo ""

# Test 2: Headless startup probe (does it crash before showing GUI?)
echo "Test 2: Headless startup probe (5s timeout)..."
LOG_FILE="/tmp/qscan-startup-$CONTAINER_NAME.log"
set +e
distrobox enter "$CONTAINER_NAME" -- bash -lc "APPIMAGE_EXTRACT_AND_RUN=1 timeout 5s '$CONTAINER_APPIMAGE' --platform offscreen" 2>&1 | tee "$LOG_FILE"
STARTUP_EXIT=${PIPESTATUS[0]}
set -e
echo ""

# Timeout returns 124 which means app ran for full timeout period (success)
if [ $STARTUP_EXIT -eq 124 ]; then
    STARTUP_STATUS="PASS"
else
    STARTUP_STATUS="FAIL (crashed with exit $STARTUP_EXIT)"
fi

# Report results
echo "========================================"
echo "=== Results ($DISTRO) ==="
echo "========================================"
echo "Self-check:     $SELFCHECK_STATUS"
echo "Startup probe:  $STARTUP_STATUS"
echo "Log file:       $LOG_FILE"
echo ""

if [ $SELFCHECK_EXIT -eq 0 ] && [ $STARTUP_EXIT -eq 124 ]; then
    echo "All tests passed"
    exit 0
else
    echo "Some tests failed"
    exit 1
fi
