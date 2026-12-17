#!/bin/bash
# Install and smoke-test the published QScan RPM from COPR in clean target containers.
#
# Usage: ./scripts/test-copr-rpm.sh [--gui] [DISTRO_IMAGE...]
#   default headless targets: fedora:43 fedora:44 fedora:45 opensuse/leap:16.0
#   --gui: launch the GUI on the host display in an ephemeral container
#          (default GUI target: fedora:45; pass a target image to pick another)

set -euo pipefail

OCI_ENGINE="${OCI_ENGINE:-podman}"
COPR_OWNER="c0xc-linux"
COPR_PROJECT="qscan"

GUI=false
TARGETS=()
for arg in "$@"; do
    case "$arg" in
        --gui)
            GUI=true
            ;;
        -h|--help)
            sed -n '2,8p' "$0"
            exit 0
            ;;
        *)
            TARGETS+=("$arg")
            ;;
    esac
done

if [ "${#TARGETS[@]}" -eq 0 ]; then
    if [ "$GUI" = true ]; then
        TARGETS=(fedora:45)
    else
        TARGETS=(fedora:43 fedora:44 fedora:45 opensuse/leap:16.0)
    fi
fi

chroot_for_image() {
    local image="$1"
    case "$image" in
        fedora:*)
            echo "fedora-${image#fedora:}-x86_64"
            ;;
        opensuse/leap:*)
            echo "opensuse-leap-${image#opensuse/leap:}-x86_64"
            ;;
        *)
            return 1
            ;;
    esac
}

install_commands_for() {
    local image="$1"
    local chroot="$2"
    case "$image" in
        fedora:*)
            printf '%s\n' \
                "dnf install -y -q dnf-plugins-core >/dev/null 2>&1" \
                "dnf copr enable -y $COPR_OWNER/$COPR_PROJECT >/dev/null 2>&1" \
                "dnf install -y -q qscan >/dev/null 2>&1"
            ;;
        opensuse/leap:*)
            local repo_url="https://download.copr.fedorainfracloud.org/results/$COPR_OWNER/$COPR_PROJECT/$chroot/"
            printf '%s\n' \
                "zypper --non-interactive --no-gpg-checks -q addrepo -f '$repo_url' copr-qscan >/dev/null 2>&1" \
                "zypper --non-interactive --no-gpg-checks -q refresh >/dev/null 2>&1" \
                "zypper --non-interactive --no-gpg-checks -q install qscan >/dev/null 2>&1"
            ;;
    esac
}

run_in_target() {
    local image="$1"
    local script="$2"
    "$OCI_ENGINE" run --rm "$image" bash -c "$script"
}

test_target() {
    local image="$1"
    local chroot
    chroot="$(chroot_for_image "$image")" || {
        echo "FAIL $image: unsupported target image"
        return 1
    }

    local install_cmds
    install_cmds="$(install_commands_for "$image" "$chroot")"
    local output
    output="$(run_in_target "$image" "set -e
$install_cmds
rpm -q qscan
QT_QPA_PLATFORM=offscreen qscan --self-check --quick 2>&1 || true
")" || { echo "FAIL $image: install failed"; return 1; }

    if ! grep -q '^scanner.enumeration_ok=1$' <<< "$output"; then
        echo "FAIL $image ($chroot): self-check did not report scanner.enumeration_ok=1"
        printf '%s\n' "$output"
        return 1
    fi

    echo "PASS $image ($chroot)"
    grep -E '^(qscan-|scanner\.enumer|status=)' <<< "$output" | sed 's/^/    /'
}

gui_target() {
    local image="$1"
    local chroot
    chroot="$(chroot_for_image "$image")" || {
        echo "FAIL $image: unsupported target image"
        return 1
    }

    local display="${DISPLAY:-}"
    if [ -z "$display" ]; then
        echo "FAIL $image: DISPLAY is not set; run from a desktop session" >&2
        return 1
    fi

    local xauthority="${XAUTHORITY:-$HOME/.Xauthority}"
    if [ ! -r "$xauthority" ]; then
        echo "FAIL $image: X authority file not readable: $xauthority" >&2
        return 1
    fi

    local install_cmds
    install_cmds="$(install_commands_for "$image" "$chroot")"

    echo "Launching QScan GUI in $image ($chroot) on display $display ..."
    "$OCI_ENGINE" run --rm --net=host \
        -e DISPLAY="$display" \
        -e XAUTHORITY="$xauthority" \
        -e QT_QPA_PLATFORM="${QT_QPA_PLATFORM:-xcb}" \
        -v /tmp/.X11-unix:/tmp/.X11-unix \
        -v "$xauthority:$xauthority:ro" \
        "$image" bash -c "set -e
$install_cmds
exec qscan
"
}

if [ "$GUI" = true ]; then
    gui_target "${TARGETS[0]}"
    exit 0
fi

failures=0
for target in "${TARGETS[@]}"; do
    if ! test_target "$target"; then
        failures=$((failures + 1))
    fi
done

if [ "$failures" -ne 0 ]; then
    echo "$failures target(s) failed" >&2
    exit 1
fi
