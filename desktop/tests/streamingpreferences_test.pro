TEMPLATE = app
QT += core gui qml dbus
CONFIG += console c++17 link_pkgconfig
CONFIG -= app_bundle
PKGCONFIG += sdl2
QMAKE_CXXFLAGS += -UNDEBUG
INCLUDEPATH += ../app
TARGET = streamingpreferences_test
SOURCES += streamingpreferences_test.cpp ../app/settings/streamingpreferences.cpp \
    ../app/cli/commandlineparser.cpp ../app/wm.cpp ../app/streaming/streamutils.cpp
HEADERS += ../app/settings/streamingpreferences.h
