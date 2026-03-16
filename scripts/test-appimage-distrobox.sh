#!/bin/bash
# Test AppImage startup on older distros via distrobox
# Tests runtime compatibility by running self-check and headless startup probe
#
# Usage: ./scripts/test-appimage-distrobox.sh [OPTIONS] [DISTRO]
#    or: ./scripts/test-appimage-distrobox.sh [OPTIONS] [APPIMAGE] [DISTRO]
#   APPIMAGE: Optional path to AppImage file (default: build/full/QScan-x86_64.AppImage)
#   DISTRO: Container image or "all" (default: debian:11)
#
# Options:
#   --recreate      Recreate test container before running tests
#   --cleanup       Remove test container(s) after tests
#   --cleanup-only  Remove test container(s) and exit
#   -h, --help      Show this help
#
# Examples:
#   ./scripts/test-appimage-distrobox.sh
#   ./scripts/test-appimage-distrobox.sh fedora:36
#   ./scripts/test-appimage-distrobox.sh --recreate --cleanup build/full/QScan*.AppImage all

set -e

DEFAULT_APPIMAGE="build/full/QScan-x86_64.AppImage"
DEFAULT_DISTRO="debian:11"
CONTAINER_APPIMAGE_DIR="/tmp/qscan-appimage-test"
RECREATE_CONTAINER=0
CLEANUP_AFTER=0
CLEANUP_ONLY=0
APPIMAGE=""
DISTRO_ARG=""
POSITIONAL_ARGS=()

usage() {
    cat <<EOF
Usage: ./scripts/test-appimage-distrobox.sh [OPTIONS] [DISTRO]
    or: ./scripts/test-appimage-distrobox.sh [OPTIONS] [APPIMAGE] [DISTRO]

APPIMAGE  Optional path to AppImage file (default: $DEFAULT_APPIMAGE)
DISTRO    Container image or "all" (default: $DEFAULT_DISTRO)

Options:
  --recreate      Recreate test container before running tests
  --cleanup       Remove test container(s) after tests
  --cleanup-only  Remove test container(s) and exit
  -h, --help      Show this help
EOF
}

container_name_for_distro() {
    local distro="$1"
    echo "qscan-test-$(echo "$distro" | tr ':/' '-')"
}

container_exists() {
    local container_name="$1"
    distrobox list | grep -Fq "$container_name"
}

remove_container() {
    local container_name="$1"

    if container_exists "$container_name"; then
        echo "Removing container: $container_name"
        distrobox rm --name "$container_name" --force
    else
        echo "Container not found (nothing to remove): $container_name"
    fi
}

run_tests_for_distro() {
    local distro="$1"
    local container_name
    local container_appimage
    local appimage_abs
    local host_appimage_in_container
    local selfcheck_exit
    local selfcheck_status
    local startup_exit
    local startup_status
    local log_file

    container_name="$(container_name_for_distro "$distro")"
    container_appimage="$CONTAINER_APPIMAGE_DIR/$(basename "$APPIMAGE")"
    appimage_abs="$(readlink -f "$APPIMAGE")"
    host_appimage_in_container="/run/host$appimage_abs"
    log_file="/tmp/qscan-startup-$container_name.log"

    if [ "$RECREATE_CONTAINER" -eq 1 ]; then
        remove_container "$container_name"
    fi

    # Create/start container if needed
    if ! container_exists "$container_name"; then
        echo "Creating $distro test container..."
        distrobox create --name "$container_name" --image "$distro"
    fi

    # Install minimal desktop baseline packages
    # The AppImage excludes GL/EGL libs (host GPU driver coupling) and expects a desktop
    # environment. Minimal container images lack these, so we install the bare minimum.
    # Fedora: sudo dnf install mesa-libGL mesa-libEGL libglvnd-glx libglvnd-opengl libXrandr
    # Debian/Ubuntu: sudo apt-get install libegl1 libgl1 libglx0 libxrandr2
    echo "Installing desktop baseline dependencies..."
    distrobox enter "$container_name" -- bash -lc "
set -e
if command -v dnf &>/dev/null; then
    sudo dnf install -y -q mesa-libGL mesa-libEGL libglvnd-glx libglvnd-opengl libXrandr
elif command -v apt-get &>/dev/null; then
    sudo DEBIAN_FRONTEND=noninteractive apt-get update -qq
    sudo DEBIAN_FRONTEND=noninteractive apt-get install -y -qq libegl1 libgl1 libglx0 libxrandr2
fi
"

    # Copy AppImage into the container FS so we avoid noexec/permission issues on host mounts
    echo "Preparing AppImage inside container..."
    distrobox enter "$container_name" -- bash -lc "
set -e
mkdir -p '$CONTAINER_APPIMAGE_DIR'
cp '$host_appimage_in_container' '$container_appimage'
chmod +x '$container_appimage'
"

    echo "========================================"
    echo "Testing AppImage: $(basename "$APPIMAGE")"
    echo "Distro: $distro"
    echo "Container: $container_name"
    echo "Container AppImage: $container_appimage"
    echo "========================================"
    echo ""

    # Test 1: Self-check (validates scanner/camera enumeration)
    echo "Test 1: Running --self-check --quick..."
    if distrobox enter "$container_name" -- env APPIMAGE_EXTRACT_AND_RUN=1 "$container_appimage" --self-check --quick; then
        selfcheck_exit=0
        selfcheck_status="PASS"
    else
        selfcheck_exit=$?
        selfcheck_status="FAIL"
    fi
    echo ""

    # Test 2: Headless startup probe (does it crash before showing GUI?)
    echo "Test 2: Headless startup probe (5s timeout)..."
    set +e
    distrobox enter "$container_name" -- bash -lc "APPIMAGE_EXTRACT_AND_RUN=1 timeout 5s '$container_appimage' --platform offscreen" 2>&1 | tee "$log_file"
    startup_exit=${PIPESTATUS[0]}
    set -e
    echo ""

    # Timeout returns 124 which means app ran for full timeout period (success)
    if [ "$startup_exit" -eq 124 ]; then
        startup_status="PASS"
    else
        startup_status="FAIL (crashed with exit $startup_exit)"
    fi

    # Report results
    echo "========================================"
    echo "=== Results ($distro) ==="
    echo "========================================"
    echo "Self-check:     $selfcheck_status"
    echo "Startup probe:  $startup_status"
    echo "Log file:       $log_file"
    echo ""

    if [ "$CLEANUP_AFTER" -eq 1 ]; then
        remove_container "$container_name"
    fi

    if [ "$selfcheck_exit" -eq 0 ] && [ "$startup_exit" -eq 124 ]; then
        return 0
    fi

    return 1
}

while [ $# -gt 0 ]; do
    case "$1" in
        --recreate)
            RECREATE_CONTAINER=1
            ;;
        --cleanup)
            CLEANUP_AFTER=1
            ;;
        --cleanup-only)
            CLEANUP_ONLY=1
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        -*)
            echo "Error: Unknown option: $1"
            echo ""
            usage
            exit 1
            ;;
        *)
            POSITIONAL_ARGS+=("$1")
            ;;
    esac
    shift
done

if [ "${#POSITIONAL_ARGS[@]}" -eq 0 ]; then
    APPIMAGE="$DEFAULT_APPIMAGE"
    DISTRO_ARG="$DEFAULT_DISTRO"
elif [ "${#POSITIONAL_ARGS[@]}" -eq 1 ]; then
    APPIMAGE="$DEFAULT_APPIMAGE"
    DISTRO_ARG="${POSITIONAL_ARGS[0]}"
elif [ "${#POSITIONAL_ARGS[@]}" -eq 2 ]; then
    APPIMAGE="${POSITIONAL_ARGS[0]}"
    DISTRO_ARG="${POSITIONAL_ARGS[1]}"
else
    echo "Error: Too many positional arguments"
    echo ""
    usage
    exit 1
fi

if [ "$DISTRO_ARG" = "all" ]; then
    DISTROS=("debian:11" "fedora:36")
else
    DISTROS=("$DISTRO_ARG")
fi

# Check if distrobox is available
if ! command -v distrobox &> /dev/null; then
    echo "Error: distrobox is not installed"
    echo "Install with: sudo dnf install distrobox  (or apt/pacman)"
    exit 1
fi

if [ "$CLEANUP_ONLY" -eq 1 ]; then
    for distro in "${DISTROS[@]}"; do
        remove_container "$(container_name_for_distro "$distro")"
    done
    exit 0
fi

# Validate AppImage exists
if [ ! -f "$APPIMAGE" ]; then
    echo "Error: AppImage not found at: $APPIMAGE"
    exit 1
fi

OVERALL_EXIT=0
for distro in "${DISTROS[@]}"; do
    if ! run_tests_for_distro "$distro"; then
        OVERALL_EXIT=1
    fi
done

if [ "$OVERALL_EXIT" -eq 0 ]; then
    echo "All tests passed"
    exit 0
fi

echo "Some tests failed"
exit 1
