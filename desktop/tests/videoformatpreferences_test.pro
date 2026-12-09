TEMPLATE = app
QT += core gui quick network concurrent dbus
CONFIG += console c++17 link_pkgconfig
CONFIG -= app_bundle
PKGCONFIG += sdl2 opus
QMAKE_CXXFLAGS += -UNDEBUG
INCLUDEPATH += ../app ../moonlight-common-c/moonlight-common-c/src \
    ../qmdnsengine/qmdnsengine/src/include ../qmdnsengine \
    ../h264bitstream
TARGET = videoformatpreferences_test
SOURCES += videoformatpreferences_test.cpp
