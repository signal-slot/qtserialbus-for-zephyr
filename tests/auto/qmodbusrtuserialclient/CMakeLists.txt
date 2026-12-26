# Copyright (C) 2022 The Qt Company Ltd.
# SPDX-License-Identifier: BSD-3-Clause

qt_internal_add_test(tst_qmodbusrtuserialclient
    SOURCES
        tst_qmodbusrtuserialclient.cpp
    LIBRARIES
        Qt::SerialBus
)
# Only for QTBUG-86533: link the QtNetwork that was built, when
# QtSerialBus links it (feature modbus-tcp).
qt_internal_extend_target(tst_qmodbusrtuserialclient CONDITION TARGET Qt::Network
    LIBRARIES
        Qt::Network
)
