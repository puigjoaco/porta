TEMPLATE = app
QT += core dbus
QT -= gui
CONFIG += console c++17 link_pkgconfig
CONFIG -= app_bundle
PKGCONFIG += sdl2 libavcodec libavutil libswscale libpipewire-0.3
DEFINES += HAVE_PIPEWIRE_CAMERA
QMAKE_CXXFLAGS += -UNDEBUG -fno-access-control
isEmpty(PORTA_TEST_SOURCE): PORTA_TEST_SOURCE = camera_test.cpp
SOURCES += $$PORTA_TEST_SOURCE \
    ../app/streaming/video/cameraencoder.cpp \
    ../app/streaming/video/camera.cpp \
    ../app/streaming/video/camerapipewire.cpp \
    ../app/streaming/video/cameraportal.cpp
HEADERS += ../app/streaming/video/cameraportal.h
