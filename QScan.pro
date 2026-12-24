# QScan
# qmake config - for Qt5 compatibility
# reduced feature set (as opposed to our cmake config)

QT += core gui widgets svg

greaterThan(QT_MAJOR_VERSION, 4): QT += widgets

TARGET = qscan
TEMPLATE = app

# C++ Standard
CONFIG += c++11

# Directories
INCLUDEPATH += inc
DEPENDPATH += inc

# SANE library
unix {
    CONFIG += link_pkgconfig
    PKGCONFIG += sane-backends
}

# OpenCV library (optional)
# unix {
#     CONFIG += link_pkgconfig
#     PKGCONFIG += opencv4
#     DEFINES += HAVE_OPENCV=1
#     SOURCES += src/processing_smart_capture_processor.cpp
#     HEADERS += inc/processing/smart_capture_processor.hpp
# }

# Source files
SOURCES += \
    src/main.cpp \
    src/core_classlogger.cpp \
    src/core_settingsmanager.cpp \
    src/core_profilesettings.cpp \
    src/processing_scan_crop_detector.cpp \
    src/processing_page_renderer.cpp \
    src/image_scan_image.cpp \
    src/processing_camera_crop_detector.cpp \
    src/scan_scanner_source.cpp \
    src/scan_scanner_backend_sane.cpp \
    src/scan_document_size.cpp \
    src/scan_webcam_source.cpp \
    src/scan_scan_manager.cpp \
    src/scan_escl_compatibility_detector.cpp \
    src/document_scanned_page.cpp \
    src/document_document.cpp \
    src/document_document_exporter.cpp \
    src/gui_scanner_selector.cpp \
    src/gui_mainwindow.cpp \
    src/gui_scan_preview_widget.cpp \
    src/gui_page_list_widget.cpp \
    src/gui_image_view_widget.cpp \
    src/gui_scan_control_panel.cpp \
    src/gui_startup_splash.cpp

# Header files
HEADERS += \
    inc/main.hpp \
    inc/core/classlogger.hpp \
    inc/core/settingsmanager.hpp \
    inc/core/profilesettings.hpp \
    inc/scan/scan_capabilities.hpp \
    inc/scan/scan_device_info.hpp \
    inc/scan/scan_source.hpp \
    inc/scan/scanner_backend.hpp \
    inc/scan/scanner_source.hpp \
    inc/scan/document_size.hpp \
    inc/scan/webcam_backend.hpp \
    inc/scan/webcam_source.hpp \
    inc/scan/scan_manager.hpp \
    inc/scan/escl_compatibility_detector.hpp \
    inc/document/scannedpage.hpp \
    inc/document/document.hpp \
    inc/document/documentexporter.hpp \
    inc/processing/scan_crop_detector.hpp \
    inc/processing/page_renderer.hpp \
    inc/image/scan_image.hpp \
    inc/processing/camera_crop_detector.hpp \
    inc/gui/scannerselector.hpp \
    inc/gui/mainwindow.hpp \
    inc/gui/scanpreviewwidget.hpp \
    inc/gui/pagelistwidget.hpp \
    inc/gui/imageviewwidget.hpp \
    inc/gui/scancontrolpanel.hpp \
    inc/gui/startup_splash.hpp

unix {
    packagesExist(libpng) {
        PKGCONFIG += libpng
        DEFINES += HAVE_PNG=1
    }
    packagesExist(libjpeg) {
        PKGCONFIG += libjpeg
        DEFINES += HAVE_JPEG=1
    }
}

RESOURCES += resources/qscan_icons.qrc


# Installation
target.path = /usr/local/bin
INSTALLS += target
