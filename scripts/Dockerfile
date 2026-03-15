ARG BASE_IMAGE
FROM ${BASE_IMAGE}

# Install SANE, GStreamer, and AppImage build dependencies
# Note: OpenCV is optional - enable with QSCAN_ENABLE_OPENCV=ON during cmake
RUN dnf install -y \
    sane-backends \
    sane-backends-devel \
    qpdf \
    qpdf-libs \
    libtiff \
    libtiff-devel \
    opencv-core \
    opencv-devel \
    gstreamer1-devel \
    gstreamer1-plugins-base-devel \
    gstreamer1-plugins-base \
    gstreamer1-plugins-good \
    wget \
    file \
    patchelf \
    desktop-file-utils \
    fuse \
    fuse-libs \
    && dnf clean all

# Install qpdf devel headers
# On Fedora/RHEL 9+ qpdf-devel is in the repo; on Rocky 8 it is absent, so fall
# back to fetching the matching headers from upstream GitHub and writing a pc file
RUN if dnf install -y qpdf-devel 2>/dev/null; then \
        echo "qpdf-devel installed from repo"; \
    else \
        echo "qpdf-devel not in repo, fetching headers from upstream source" && \
        QPDF_VER=$(rpm -q --qf '%{VERSION}' qpdf-libs) && \
        cd /tmp && \
        wget -q "https://github.com/qpdf/qpdf/archive/refs/tags/release-qpdf-${QPDF_VER}.tar.gz" -O qpdf-src.tar.gz && \
        tar -xzf qpdf-src.tar.gz "qpdf-release-qpdf-${QPDF_VER}/include/" && \
        cp -r "qpdf-release-qpdf-${QPDF_VER}/include/qpdf" /usr/include/qpdf && \
        QPDF_SO_REAL=$(ls -1 /usr/lib64/libqpdf.so.* | sort -V | tail -n1) && \
        ln -sf "$(basename "$QPDF_SO_REAL")" /usr/lib64/libqpdf.so && \
        printf '[Description]\nName: libqpdf\nDescription: QPDF library\nVersion: %s\nCflags: -I/usr/include\nLibs: -L/usr/lib64 -lqpdf\n' "$QPDF_VER" \
            > /usr/lib64/pkgconfig/libqpdf.pc && \
        rm -rf "qpdf-release-qpdf-${QPDF_VER}" qpdf-src.tar.gz; \
    fi

# Download appimagetool and extract it (because FUSE)
RUN cd /tmp && \
    wget -q https://github.com/AppImage/AppImageKit/releases/download/continuous/appimagetool-x86_64.AppImage -O appimagetool.AppImage && \
    chmod +x appimagetool.AppImage && \
    ./appimagetool.AppImage --appimage-extract && \
    mv squashfs-root /opt/appimagetool && \
    ln -s /opt/appimagetool/AppRun /usr/local/bin/appimagetool && \
    rm appimagetool.AppImage

