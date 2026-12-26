# Copyright (C) 2022 The Qt Company Ltd.
# SPDX-License-Identifier: BSD-3-Clause

#####################################################################
## tst_qmodbuscommevent Test:
#####################################################################

qt_internal_add_test(tst_qmodbuscommevent
    SOURCES
        tst_qmodbuscommevent.cpp
    LIBRARIES
        Qt::SerialBus
        Qt::SerialBusPrivate
)
# Only for QTBUG-86533: link the QtNetwork that was built, when
# QtSerialBus links it (feature modbus-tcp).
qt_internal_extend_target(tst_qmodbuscommevent CONDITION TARGET Qt::Network
    LIBRARIES
        Qt::Network
)
