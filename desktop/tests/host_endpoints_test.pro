TEMPLATE = app
QT += core gui network testlib
CONFIG += console c++17 testcase
CONFIG -= app_bundle
TARGET = host_endpoints_test
INCLUDEPATH += ../app ../moonlight-common-c/moonlight-common-c/src
SOURCES += host_endpoints_test.cpp ../app/backend/nvcomputer.cpp ../app/backend/nvhttp.cpp \
    ../app/backend/nvaddress.cpp ../app/backend/nvapp.cpp ../app/backend/identitymanager.cpp \
    ../app/settings/compatfetcher.cpp
HEADERS += ../app/backend/nvhttp.h ../app/settings/compatfetcher.h
LIBS += -lssl -lcrypto
