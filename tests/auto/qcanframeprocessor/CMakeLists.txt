# Copyright (C) 2022 The Qt Company Ltd.
# SPDX-License-Identifier: BSD-3-Clause

if(NOT QT_BUILD_STANDALONE_TESTS AND NOT QT_BUILDING_QT)
    cmake_minimum_required(VERSION 3.16)
    project(tst_qcanframeprocessor LANGUAGES CXX)
    find_package(Qt6BuildInternals REQUIRED COMPONENTS STANDALONE_TEST)
endif()

qt_internal_add_test(tst_qcanframeprocessor
    SOURCES
        tst_qcanframeprocessor.cpp
    LIBRARIES
        Qt::SerialBus
        Qt::SerialBusPrivate
)
# Only for QTBUG-86533: link the QtNetwork that was built, when
# QtSerialBus links it (feature modbus-tcp).
qt_internal_extend_target(tst_qcanframeprocessor CONDITION TARGET Qt::Network
    LIBRARIES
        Qt::Network
)
