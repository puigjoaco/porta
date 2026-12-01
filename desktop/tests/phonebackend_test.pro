QT += core network concurrent
QT -= gui
CONFIG += console c++17
CONFIG -= app_bundle
QMAKE_CXXFLAGS += -UNDEBUG
TARGET = phonebackend_test
SOURCES += phonebackend_test.cpp ../app/backend/phonebackend.cpp \
           ../app/backend/localroleguard.cpp ../app/backend/phonemanager.cpp ../app/backend/phonemdns.cpp
HEADERS += ../app/backend/phonebackend.h ../app/backend/localroleguard.h ../app/backend/phonemanager.h ../app/backend/phonemdns.h
INCLUDEPATH += ../qmdnsengine/qmdnsengine/src/include ../qmdnsengine
# Reuse the static mDNS library from the normal out-of-tree application build.
isEmpty(QMDNS_LIBDIR): QMDNS_LIBDIR = $$OUT_PWD/../app/qmdnsengine
LIBS += -L$$QMDNS_LIBDIR -lqmdnsengine
