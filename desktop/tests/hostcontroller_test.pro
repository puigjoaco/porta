QT += core gui network testlib
CONFIG += console c++17
CONFIG -= app_bundle
QMAKE_CXXFLAGS += -UNDEBUG
TARGET = hostcontroller_test
SOURCES += hostcontroller_test.cpp ../app/backend/hostcontroller.cpp ../app/backend/localroleguard.cpp
HEADERS += ../app/backend/hostcontroller.h ../app/backend/localroleguard.h
