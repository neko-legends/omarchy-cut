QT += core gui qml quick quickcontrols2 dbus

CONFIG += c++17 release link_pkgconfig
PKGCONFIG += mlt++-7
TARGET = omarchy-cut
TEMPLATE = app

HEADERS += \
    src/cli.h \
    src/exporter.h \
    src/filepicker.h \
    src/player.h \
    src/portalfilepicker.h \
    src/project.h \
    src/theme.h \
    src/translator.h \
    src/videooutput.h \
    src/waveforms.h

SOURCES += \
    src/main.cpp \
    src/cli.cpp \
    src/exporter.cpp \
    src/player.cpp \
    src/portalfilepicker.cpp \
    src/project.cpp \
    src/theme.cpp \
    src/translator.cpp \
    src/videooutput.cpp \
    src/waveforms.cpp

RESOURCES += src/resources.qrc
