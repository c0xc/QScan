Name:           qscan
Version:        1.1.0
Release:        1%{?dist}
Summary:        Document scanning application

License:        GPL-3.0-only
URL:            https://github.com/c0xc/QScan
Source0:        %{url}/archive/refs/tags/v%{version}.tar.gz#/%{name}-%{version}.tar.gz

BuildRequires:  cmake
BuildRequires:  desktop-file-utils
BuildRequires:  gcc-c++

%if 0%{?fedora} || 0%{?rhel}
BuildRequires:  pkgconf-pkg-config
BuildRequires:  qt6-qtbase-devel
BuildRequires:  qt6-qtsvg-devel
BuildRequires:  qt6-qtpdf-devel
BuildRequires:  gstreamer1-devel
BuildRequires:  gstreamer1-plugins-base-devel
Requires:       sane-backends-libs
%else
BuildRequires:  pkgconf-pkg-config
BuildRequires:  qt6-base-devel
BuildRequires:  qt6-svg-devel
BuildRequires:  qt6-pdf-devel
BuildRequires:  gstreamer-devel
BuildRequires:  gstreamer-plugins-base-devel
BuildRequires:  hicolor-icon-theme
Requires:       sane-backends
Requires:       hicolor-icon-theme
%endif

BuildRequires:  qpdf-devel
BuildRequires:  libtiff-devel
BuildRequires:  opencv-devel

%description
QScan is a Qt-based document scanning application. It supports SANE and
eSCL network scanners and webcams, and exports scans as images or PDF.

%prep
%autosetup -n QScan-%{version}

%build
%cmake \
    -DQSCAN_ENABLE_GSTREAMER=ON \
    -DQSCAN_ENABLE_QPDF=ON \
    -DQSCAN_ENABLE_TIFF=ON \
    -DQSCAN_ENABLE_OPENCV=ON
%cmake_build

%install
%cmake_install

install -d %{buildroot}%{_datadir}/applications
cat > %{buildroot}%{_datadir}/applications/qscan.desktop << 'EOF'
[Desktop Entry]
Type=Application
Name=QScan
Comment=Document Scanner Application
Exec=qscan
Icon=qscan
Categories=Office;Scanning;
Terminal=false
StartupWMClass=QScan
EOF

install -Dm644 resources/icons/QScan_17719790191e44_1.png \
    %{buildroot}%{_datadir}/icons/hicolor/256x256/apps/qscan.png

%check
desktop-file-validate %{buildroot}%{_datadir}/applications/qscan.desktop

%files
%license LICENSE.txt
%{_bindir}/qscan
%{_datadir}/applications/qscan.desktop
%{_datadir}/icons/hicolor/256x256/apps/qscan.png

%changelog
* Mon Dec 28 2026 Philip Seeger <philip@c0xc.net> - 1.1.0-1
- Release 1.1.0
* Sun Dec 27 2026 Philip Seeger <philip@c0xc.net> - 1.0.3-1
- Release 1.0.3
* Sun Dec 27 2026 Philip Seeger <philip@c0xc.net> - 1.0.2-1
- Release 1.0.2
* Thu Dec 24 2026 Philip Seeger <philip@c0xc.net> - 1.0.1-1
- Release 1.0.1
* Wed Dec 16 2026 Philip Seeger <p@c0xc.net> - 1.0.0-1
- Initial package
