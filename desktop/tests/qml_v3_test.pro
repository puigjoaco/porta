QT += quick qml quickcontrols2 svg qmltest testlib
CONFIG += console c++17 testcase
CONFIG -= app_bundle
TARGET = qml_v3_test
SOURCES += qml_v3_test.cpp ../app/streaming/video/portaoverlay.cpp
RESOURCES += ../app/qml.qrc ../app/resources.qrc
