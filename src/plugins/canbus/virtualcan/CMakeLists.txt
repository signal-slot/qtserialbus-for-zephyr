# Copyright (C) 2022 The Qt Company Ltd.
# SPDX-License-Identifier: BSD-3-Clause

#####################################################################
## VirtualCanBusPlugin Plugin:
#####################################################################

# On Zephyr the plugin is not imported by default: it works over TCP, and a
# firmware has a network stack only when it asks for one. A static Qt
# imports its default plugins into every application that links
# QtSerialBus, so a firmware for CAN alone would get QTcpServer and the
# socket engine, and its link would need sockets it does not have. An
# application that wants the plugin imports it with qt_import_plugins().
qt_internal_add_plugin(VirtualCanBusPlugin
    OUTPUT_NAME qtvirtualcanbus
    PLUGIN_TYPE canbus
    DEFAULT_IF NOT ZEPHYR
    SOURCES
        main.cpp
        virtualcanbackend.cpp virtualcanbackend.h
    LIBRARIES
        Qt::Core
        Qt::Network
        Qt::SerialBus
)
