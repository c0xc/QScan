#!/bin/bash
# Build a QScan RPM against a distro's repository Qt inside that distro's container.
# Output: build/rpm/<distro>/RPMS/
#
# Usage: ./scripts/build-rpm.sh [--rebuild-image] [DISTRO_IMAGE]
#   DISTRO_IMAGE   default: fedora:45
#   --rebuild-image  force rebuild of the derived rpmbuild image

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
OCI_ENGINE="${OCI_ENGINE:-podman}"

IMAGE="fedora:45"
REBUILD_IMAGE=false
for arg in "$@"; do
    case "$arg" in
        --rebuild-image)
            REBUILD_IMAGE=true
            ;;
        -h|--help)
            sed -n '2,8p' "$0"
            exit 0
            ;;
        *)
            IMAGE="$arg"
            ;;
    esac
done

case "$IMAGE" in
    fedora:*|rocky:*|centos*|quay.io/centos*)
        DOCKERFILE="$PROJECT_DIR/packaging/Dockerfile.fedora"
        ;;
    opensuse/*|registry.opensuse.org/*)
        DOCKERFILE="$PROJECT_DIR/packaging/Dockerfile.opensuse"
        ;;
    *)
        echo "No rpmbuild recipe for image: $IMAGE" >&2
        exit 1
        ;;
esac

DISTRO_TAG="$(echo "$IMAGE" | tr ':/.' '---')"
BUILD_IMAGE="qscan-rpmbuild-$DISTRO_TAG"
WORK_DIR="$PROJECT_DIR/build/rpm/$DISTRO_TAG"

if ! command -v "$OCI_ENGINE" &> /dev/null; then
    echo "Error: $OCI_ENGINE is not installed" >&2
    exit 1
fi

if [ "$REBUILD_IMAGE" = true ]; then
    echo "Forcing rebuild of image '$BUILD_IMAGE'..."
    "$OCI_ENGINE" rmi -f "$BUILD_IMAGE" 2>/dev/null || true
fi

if ! "$OCI_ENGINE" image exists "$BUILD_IMAGE"; then
    echo "Building image '$BUILD_IMAGE' from '$IMAGE'..."
    "$OCI_ENGINE" build \
        --build-arg BASE_IMAGE="$IMAGE" \
        -t "$BUILD_IMAGE" \
        -f "$DOCKERFILE" \
        "$PROJECT_DIR"
fi

VERSION="$(awk '/^Version:/ {print $2; exit}' "$PROJECT_DIR/packaging/qscan.spec")"
if [ -z "$VERSION" ]; then
    echo "Error: no Version in packaging/qscan.spec" >&2
    exit 1
fi

rm -rf "$WORK_DIR"
mkdir -p "$WORK_DIR"/{BUILD,BUILDROOT,RPMS,SOURCES,SPECS,SRPMS}
cp "$PROJECT_DIR/packaging/qscan.spec" "$WORK_DIR/SPECS/qscan.spec"

# Source archive from the committed tree: matches what COPR/OBS fetch from a tag.
git -C "$PROJECT_DIR" archive --format=tar.gz \
    --prefix="QScan-$VERSION/" \
    -o "$WORK_DIR/SOURCES/qscan-$VERSION.tar.gz" HEAD

echo "Building QScan $VERSION RPM for $IMAGE in '$BUILD_IMAGE'..."
"$OCI_ENGINE" run --rm \
    -v "$WORK_DIR:/rpmbuild:Z" \
    "$BUILD_IMAGE" \
    rpmbuild -ba /rpmbuild/SPECS/qscan.spec --define '_topdir /rpmbuild'

echo "RPMs:"
find "$WORK_DIR/RPMS" -name '*.rpm' -print
