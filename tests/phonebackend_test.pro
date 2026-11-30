QT += core network concurrent
QT -= gui
CONFIG += console c++17
CONFIG -= app_bundle
QMAKE_CXXFLAGS += -UNDEBUG
TARGET = phonebackend_test
SOURCES += phonebackend_test.cpp ../app/backend/phonebackend.cpp \
           ../app/backend/localroleguard.cpp ../app/backend/phonemanager.cpp
HEADERS += ../app/backend/phonebackend.h ../app/backend/localroleguard.h ../app/backend/phonemanager.h
