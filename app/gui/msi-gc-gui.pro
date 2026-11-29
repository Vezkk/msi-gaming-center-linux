# SPDX-License-Identifier: MIT
QT += widgets network
CONFIG += c++17 warn_on
QMAKE_CXXFLAGS += -Wall -Wextra -Wpedantic
TARGET = msi-gc-gui
TEMPLATE = app

HEADERS += \
    toggleswitch.h \
    fancurvewidget.h \
    ledtab.h \
    fantab.h \
    settingstab.h \
    startup.h \
    mainwindow.h \
    ../sudohelper.h

SOURCES += \
    main.cpp \
    toggleswitch.cpp \
    fancurvewidget.cpp \
    ledtab.cpp \
    fantab.cpp \
    settingstab.cpp \
    startup.cpp \
    mainwindow.cpp \
    ../sudohelper.cpp
