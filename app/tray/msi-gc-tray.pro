# SPDX-License-Identifier: MIT
QT += widgets
CONFIG += c++17 warn_on
QMAKE_CXXFLAGS += -Wall -Wextra -Wpedantic
TARGET = msi-gc-tray
TEMPLATE = app

HEADERS += ../sudohelper.h
SOURCES += main.cpp ../sudohelper.cpp
