TEMPLATE = app
QT = core
CONFIG += console c++17
CONFIG -= app_bundle
QMAKE_CXXFLAGS += -UNDEBUG
TARGET = lifetimelogger_test
SOURCES += lifetimelogger_test.cpp
HEADERS += ../app/lifetimelogger.h
