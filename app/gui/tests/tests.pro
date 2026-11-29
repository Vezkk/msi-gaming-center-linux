# SPDX-License-Identifier: MIT
QT += testlib widgets network
CONFIG += c++17 warn_on
QMAKE_CXXFLAGS += -Wall -Wextra -Wpedantic
TARGET = tst_gui
TEMPLATE = app

INCLUDEPATH += .. ../..

HEADERS += \
    ../toggleswitch.h \
    ../fancurvewidget.h \
    ../fantab.h \
    ../ledtab.h \
    ../mainwindow.h \
    ../settingstab.h \
    ../startup.h \
    ../../sudohelper.h

SOURCES += \
    tst_gui.cpp \
    ../toggleswitch.cpp \
    ../fancurvewidget.cpp \
    ../fantab.cpp \
    ../ledtab.cpp \
    ../mainwindow.cpp \
    ../settingstab.cpp \
    ../startup.cpp \
    ../../sudohelper.cpp
