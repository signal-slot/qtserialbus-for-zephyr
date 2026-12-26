# Copyright (C) 2022 The Qt Company Ltd.
# SPDX-License-Identifier: BSD-3-Clause

#####################################################################
## tst_qcanbus Test:
#####################################################################

qt_internal_add_test(tst_qcanbus
    SOURCES
        tst_qcanbus.cpp
    LIBRARIES
        Qt::SerialBus
)
# Only for QTBUG-86533: link the QtNetwork that was built, when
# QtSerialBus links it (feature modbus-tcp).
qt_internal_extend_target(tst_qcanbus CONDITION TARGET Qt::Network
    LIBRARIES
        Qt::Network
)

# should be
# qt6_import_plugins(tst_qcanbus INCLUDE TestCanBusPlugin)
# but qt6_import_plugins does not work here
target_link_libraries(tst_qcanbus PRIVATE TestCanBusPlugin)
