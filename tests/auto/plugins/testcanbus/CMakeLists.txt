# Copyright (C) 2022 The Qt Company Ltd.
# SPDX-License-Identifier: BSD-3-Clause

#####################################################################
## TestCanBusPlugin Plugin:
#####################################################################

qt_internal_add_plugin(TestCanBusPlugin
    OUTPUT_NAME qttestcanbus
    PLUGIN_TYPE canbus
    DEFAULT_IF FALSE
    TEST_PLUGIN
    STATIC
    SOURCES
        testcanbackend.cpp testcanbackend.h
        main.cpp
    LIBRARIES
        Qt::Core
        Qt::SerialBus
)
# Only for QTBUG-86533: link the QtNetwork that was built, when
# QtSerialBus links it (feature modbus-tcp).
qt_internal_extend_target(TestCanBusPlugin CONDITION TARGET Qt::Network
    LIBRARIES
        Qt::Network
)
