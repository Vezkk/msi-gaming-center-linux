QT += testlib widgets
CONFIG += c++17 warn_on
QMAKE_CXXFLAGS += -Wall -Wextra -Wpedantic
TARGET = tst_gui
TEMPLATE = app

INCLUDEPATH += .. ../..

HEADERS += \
    ../toggleswitch.h \
    ../fancurvewidget.h \
    ../../sudohelper.h

SOURCES += \
    tst_gui.cpp \
    ../toggleswitch.cpp \
    ../fancurvewidget.cpp \
    ../../sudohelper.cpp
