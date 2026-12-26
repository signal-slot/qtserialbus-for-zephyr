# Copyright (C) 2022 The Qt Company Ltd.
# SPDX-License-Identifier: BSD-3-Clause

#####################################################################
## tst_qmodbusreply Test:
#####################################################################

qt_internal_add_test(tst_qmodbusreply
    SOURCES
        tst_qmodbusreply.cpp
    LIBRARIES
        Qt::SerialBus
)
# Only for QTBUG-86533: link the QtNetwork that was built, when
# QtSerialBus links it (feature modbus-tcp).
qt_internal_extend_target(tst_qmodbusreply CONDITION TARGET Qt::Network
    LIBRARIES
        Qt::Network
)
