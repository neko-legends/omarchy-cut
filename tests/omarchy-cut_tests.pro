QT += core gui quick quickcontrols2 testlib dbus
CONFIG += c++17 testcase link_pkgconfig
PKGCONFIG += mlt++-7
TARGET = omarchy-cut_tests
TEMPLATE = app

INCLUDEPATH += ../src

HEADERS += ../src/waveforms.h ../src/player.h ../src/project.h ../src/exporter.h ../src/theme.h ../src/translator.h
SOURCES += omarchy-cut_tests.cpp ../src/waveforms.cpp ../src/player.cpp ../src/project.cpp ../src/exporter.cpp ../src/theme.cpp ../src/translator.cpp
