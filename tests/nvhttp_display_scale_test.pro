QT += core gui network testlib
CONFIG += console c++17 testcase
CONFIG -= app_bundle
TARGET = nvhttp_display_scale_test
INCLUDEPATH += ../app ../moonlight-common-c/moonlight-common-c/src
SOURCES += nvhttp_display_scale_test.cpp ../app/backend/nvhttp.cpp \
           ../app/backend/nvaddress.cpp ../app/backend/identitymanager.cpp
HEADERS += ../app/backend/nvhttp.h
LIBS += -lssl -lcrypto
