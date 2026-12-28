# QScan - A "Linux first" scanning application -- [c0xc], 2026

cmake_minimum_required(VERSION 3.10)
project(QScan LANGUAGES CXX)

#Warnings
#Keep helper utilities around even if not wired yet.
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    add_compile_options(-Wno-unused-function)
endif()

# C++ Standard
set(CMAKE_CXX_STANDARD 11)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Qt setup
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)

# Find Qt (try Qt6 first, fall back to Qt5)
find_package(Qt6 COMPONENTS Core Gui Widgets Network QUIET)
if(Qt6_FOUND)
    message(STATUS "Found Qt6")
    set(QT_VERSION_MAJOR 6)
    set(QT_FOUND TRUE)
else()
    find_package(Qt5 COMPONENTS Core Gui Widgets Network QUIET)
    if(Qt5_FOUND)
        message(STATUS "Found Qt5")
        set(QT_VERSION_MAJOR 5)
        set(QT_FOUND TRUE)
    else()
        message(FATAL_ERROR "Neither Qt6 nor Qt5 found. Please install Qt development packages.")
    endif()
endif()

# Optional QtPdf support (PDF import)
# NOTE: QtPdf (Qt's PDF module) is used to READ/RENDER PDFs into images for import
#       This is unrelated to the "qpdf" library (lowercase), which is used below only
#       for OPTIONAL metadata injection into exported PDFs
set(QSCAN_HAVE_QTPDF OFF)
if(QT_VERSION_MAJOR EQUAL 6)
    find_package(Qt6 COMPONENTS Pdf QUIET)
    if(TARGET Qt6::Pdf)
        set(QSCAN_HAVE_QTPDF ON)
    endif()
else()
    find_package(Qt5 COMPONENTS Pdf QUIET)
    if(TARGET Qt5::Pdf)
        set(QSCAN_HAVE_QTPDF ON)
    endif()
endif()

# Optional QtSvg support (SVG icons)
# NOTE: QScan ships a few SVG icons in the Qt resource file
set(QSCAN_HAVE_QTSVG OFF)
if(QT_VERSION_MAJOR EQUAL 6)
    find_package(Qt6 COMPONENTS Svg QUIET)
    if(TARGET Qt6::Svg)
        set(QSCAN_HAVE_QTSVG ON)
    endif()
else()
    find_package(Qt5 COMPONENTS Svg QUIET)
    if(TARGET Qt5::Svg)
        set(QSCAN_HAVE_QTSVG ON)
    endif()
endif()

if(QSCAN_HAVE_QTSVG)
    message(STATUS "QtSvg enabled: SVG icons supported")
    add_compile_definitions(QSCAN_HAVE_QTSVG=1)
else()
    message(STATUS "QtSvg disabled: SVG icons may not render")
endif()

if(QSCAN_HAVE_QTPDF)
    message(STATUS "QtPdf enabled: PDF import via QtPdf")
    add_compile_definitions(QSCAN_HAVE_QTPDF=1)
else()
    message(STATUS "QtPdf disabled: PDF import not available")
endif()

# GStreamer support for webcam backend - optional, fallback would be Qt6
option(QSCAN_ENABLE_GSTREAMER "Enable GStreamer for webcam capture (cross-platform)" OFF)

# Default QtCamera backend (Qt Multimedia) - At6 only
set(QSCAN_HAVE_QTCAMERA OFF)
if(QT_VERSION_MAJOR EQUAL 6 AND NOT QSCAN_ENABLE_GSTREAMER)
    find_package(Qt6 COMPONENTS Multimedia QUIET)
    if(TARGET Qt6::Multimedia)
        set(QSCAN_HAVE_QTCAMERA ON)
    endif()
endif()

if(QSCAN_HAVE_QTCAMERA)
    message(STATUS "QtCamera enabled: webcam capture via Qt Multimedia")
    add_compile_definitions(USE_QTCAMERA=1)
else()
    if(QSCAN_ENABLE_GSTREAMER)
        message(STATUS "GStreamer enabled (using GStreamer for webcam capture)")
    else()
        message(STATUS "QtCamera disabled: Qt6 Multimedia not found") # this would be a build error
    endif()
endif()

# SANE is loaded at runtime via dlopen (no link-time or compile-time dependency)
find_package(PkgConfig REQUIRED)

# Optional qpdf library (PDF metadata post-processing)
# NOTE: This is the external "qpdf" library, NOT QtPdf
# Default OFF to avoid adding a runtime lib dependency for local builds.
option(QSCAN_ENABLE_QPDF "Enable QPDF for richer PDF metadata" OFF)
if(QSCAN_ENABLE_QPDF)
    pkg_check_modules(QPDF QUIET libqpdf)
    if(QPDF_FOUND)
        message(STATUS "QPDF enabled: PDF metadata injection")
        add_compile_definitions(HAVE_QPDF=1)
        include_directories(${QPDF_INCLUDE_DIRS})
        # newUnicodeString() was added in qpdf 8.4.0; flag its presence for the compat helper
        if(QPDF_VERSION VERSION_GREATER_EQUAL "8.4.0")
            add_compile_definitions(HAVE_QPDF_UNICODE_STRING=1)
        endif()
    else()
        message(STATUS "QPDF not found: Extra PDF metadata not supported")
    endif()
endif()

# PNG and JPEG encoders are optional; Qt writer covers builds without them
find_package(PNG)
find_package(JPEG)

# Optional libtiff support for multi-page TIFF export
option(QSCAN_ENABLE_TIFF "Enable libtiff for multi-page TIFF export" OFF)
if(QSCAN_ENABLE_TIFF)
    find_package(TIFF QUIET)
    if(TIFF_FOUND)
        message(STATUS "TIFF enabled: multi-page TIFF export supported")
        add_compile_definitions(HAVE_TIFF=1)
    else()
        message(STATUS "TIFF requested but not found: TIFF export not available")
    endif()
else()
    message(STATUS "TIFF disabled: TIFF export not available")
endif()

if(QSCAN_ENABLE_GSTREAMER)
    pkg_check_modules(GSTREAMER REQUIRED gstreamer-1.0 gstreamer-app-1.0 gstreamer-video-1.0)
    if(GSTREAMER_FOUND)
        message(STATUS "GStreamer enabled: webcam capture via GStreamer")
        add_compile_definitions(USE_GSTREAMER=1)
        include_directories(${GSTREAMER_INCLUDE_DIRS})
    endif()
endif()

# OpenCV support for image processing like camera auto-crop - optional
option(QSCAN_ENABLE_OPENCV "Enable OpenCV for advanced image processing" OFF)

# Optional AnyScan mobile source backend
option(QSCAN_ENABLE_MOBILE_SOURCE "Enable AnyScan mobile source backend" OFF)
if(QSCAN_ENABLE_MOBILE_SOURCE)
    add_compile_definitions(QSCAN_ENABLE_MOBILE_SOURCE=1)
    find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS WebSockets)
    # Ed25519 identity uses libcrypto: Qt has no signing API. Only the mobile
    # build needs this, so the default build gains no new dependency.
    find_package(OpenSSL REQUIRED)
    message(STATUS "Mobile source enabled: AnyScan phone capture backend")
else()
    message(STATUS "Mobile source disabled")
endif()

if(QSCAN_ENABLE_OPENCV)
    # Only require core and imgproc modules (not the full OpenCV suite)
    find_package(OpenCV REQUIRED COMPONENTS core imgproc)
    if(OpenCV_FOUND)
        message(STATUS "OpenCV enabled: Advanced image processing")
        add_compile_definitions(HAVE_OPENCV=1)
    endif()
endif()

# Include directories
include_directories(
    ${CMAKE_SOURCE_DIR}/inc
)

if(TIFF_FOUND)
    include_directories(${TIFF_INCLUDE_DIRS})
endif()

if(QSCAN_ENABLE_OPENCV)
    include_directories(${OpenCV_INCLUDE_DIRS})
endif()

# Source files
set(SOURCES
    src/main.cpp
    src/core_classlogger.cpp
    src/core_runtime_selfcheck.cpp
    src/core_settingsmanager.cpp
    src/core_profilesettings.cpp
    src/core_buildinfo.cpp
    
    # Image container
    src/image_scan_image.cpp

    # Processing - always available (Qt-only)
    src/processing_scan_crop_detector.cpp
    src/processing_blank_page_detector.cpp
    src/processing_page_renderer.cpp
    src/processing_camera_crop_detector.cpp
    
    # Document model
    src/document_scanned_page.cpp
    src/document_document.cpp
    src/document_document_exporter.cpp
    src/document_pdf_importer.cpp
    
    # Scan backend
    src/scan_scan_manager.cpp
    src/scan_scanner_source.cpp
    src/scan_scanner_source_additions.cpp
    src/scan_scanner_backend_sane.cpp
    src/scan_document_size.cpp
    src/scan_scanner_backend_escl.cpp
    src/scan_escl_probe.cpp
    src/scan_escl_compatibility_detector.cpp
    src/scan_escl_url.cpp
    src/scan_webcam_source.cpp
    src/scan_document_scan_controller.cpp
    
    # GUI
    src/gui_mainwindow.cpp
    src/gui_settings_window.cpp
    src/gui_scan_preview_widget.cpp
    src/gui_page_list_widget.cpp
    src/gui_image_view_widget.cpp
    src/gui_scanner_selector.cpp
    src/gui_scan_control_panel.cpp
    src/gui_startup_splash.cpp

    resources/qscan_icons.qrc
)

# Webcam backend implementations (selected by configuration)
if(QSCAN_ENABLE_GSTREAMER)
    list(APPEND SOURCES src/scan_webcam_source_gstreamer.cpp)
endif()

if(QSCAN_HAVE_QTCAMERA)
    list(APPEND SOURCES src/scan_webcam_source_qtcamera.cpp)
endif()

# Header files with Q_OBJECT that need MOC processing
set(HEADERS_WITH_MOC
    inc/document/document.hpp
    inc/scan/scan_source.hpp
    inc/scan/scanner_source.hpp
    inc/scan/webcam_source.hpp
    inc/scan/scan_manager.hpp
    inc/scan/document_scan_controller.hpp
    inc/gui/mainwindow.hpp
    inc/gui/settingswindow.hpp
    inc/gui/scanpreviewwidget.hpp
    inc/gui/pagelistwidget.hpp
    inc/gui/imageviewwidget.hpp
    inc/gui/scannerselector.hpp
    inc/gui/scancontrolpanel.hpp
)

if(QSCAN_ENABLE_MOBILE_SOURCE)
    list(APPEND SOURCES src/scan_mobile_source.cpp)
    list(APPEND SOURCES src/gui_mobile_window_ui.cpp)
    list(APPEND HEADERS_WITH_MOC inc/scan/mobile_source.hpp)
    list(APPEND HEADERS_WITH_MOC inc/gui/mobile_window_ui.hpp)
endif()

# Create executable
add_executable(qscan ${SOURCES} ${HEADERS_WITH_MOC})

if(QT_VERSION_MAJOR EQUAL 6)
    find_package(Qt6 COMPONENTS LinguistTools QUIET)
    if(TARGET Qt6::lrelease)
        file(GLOB QSCAN_TS_FILES RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}"
            CONFIGURE_DEPENDS languages/*.ts)
        qt_add_translations(qscan
            TS_FILES ${QSCAN_TS_FILES}
            RESOURCE_PREFIX "/i18n")
    endif()
endif()

# Link libraries
if(QT_VERSION_MAJOR EQUAL 6)
    target_link_libraries(qscan
        Qt6::Core
        Qt6::Gui
        Qt6::Widgets
        Qt6::Network
        $<$<BOOL:${QSCAN_HAVE_QTPDF}>:Qt6::Pdf>
        $<$<BOOL:${QSCAN_HAVE_QTSVG}>:Qt6::Svg>
        $<$<BOOL:${QSCAN_HAVE_QTCAMERA}>:Qt6::Multimedia>
        ${CMAKE_DL_LIBS}
    )
else()
    target_link_libraries(qscan
        Qt5::Core
        Qt5::Gui
        Qt5::Widgets
        Qt5::Network
        $<$<BOOL:${QSCAN_HAVE_QTPDF}>:Qt5::Pdf>
        $<$<BOOL:${QSCAN_HAVE_QTSVG}>:Qt5::Svg>
        $<$<BOOL:${QSCAN_HAVE_QTCAMERA}>:Qt5::Multimedia>
        ${CMAKE_DL_LIBS}
    )
endif()

if(TIFF_FOUND)
    if(TARGET TIFF::TIFF)
        target_link_libraries(qscan TIFF::TIFF)
    else()
        target_link_libraries(qscan ${TIFF_LIBRARIES})
    endif()
endif()

if(PNG_FOUND)
    target_compile_definitions(qscan PRIVATE HAVE_PNG=1)
    target_link_libraries(qscan PNG::PNG)
endif()
if(JPEG_FOUND)
    target_compile_definitions(qscan PRIVATE HAVE_JPEG=1)
    target_link_libraries(qscan JPEG::JPEG)
endif()

# Link OpenCV only if enabled
if(QSCAN_ENABLE_OPENCV)
    target_link_libraries(qscan ${OpenCV_LIBS})
endif()

# Link GStreamer only if enabled
if(QSCAN_ENABLE_GSTREAMER)
    target_link_libraries(qscan ${GSTREAMER_LIBRARIES})
    target_link_directories(qscan PRIVATE ${GSTREAMER_LIBRARY_DIRS})
endif()

# Link QPDF only if enabled+found
if(QSCAN_ENABLE_QPDF AND QPDF_FOUND)
    target_link_libraries(qscan ${QPDF_LIBRARIES})
    target_link_directories(qscan PRIVATE ${QPDF_LIBRARY_DIRS})
endif()

# Link QtWebSockets and libcrypto for mobile source
if(QSCAN_ENABLE_MOBILE_SOURCE)
    target_link_libraries(qscan Qt${QT_VERSION_MAJOR}::WebSockets)
    target_link_libraries(qscan OpenSSL::Crypto)
endif()

# SANE isolation helper (AppImage mode)
# Small C binary that runs SANE in a separate process with clean LD_LIBRARY_PATH,
# avoiding the lib-conflict class where host SANE backends fail against bundled libs.
add_executable(qscan-sane-helper src/scan_sane_helper.cpp)
set_target_properties(qscan-sane-helper PROPERTIES
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF
)
target_link_libraries(qscan-sane-helper ${CMAKE_DL_LIBS})

# Installation
install(TARGETS qscan DESTINATION bin)

# AppImage bundles the helper from the build tree; the native binary does not use it
option(QSCAN_INSTALL_SANE_HELPER "Install SANE isolation helper" OFF)
if(QSCAN_INSTALL_SANE_HELPER)
    install(TARGETS qscan-sane-helper DESTINATION bin)
endif()
