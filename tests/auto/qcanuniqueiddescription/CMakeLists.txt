# Copyright (C) 2022 The Qt Company Ltd.
# SPDX-License-Identifier: BSD-3-Clause

get_filename_component(SHARED_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../shared ABSOLUTE)

qt_internal_add_test(tst_qcanuniqueiddescription
    SOURCES
        tst_qcanuniqueiddescription.cpp
    INCLUDE_DIRECTORIES
        ${SHARED_DIR}
    LIBRARIES
        Qt::SerialBus
        Qt::SerialBusPrivate
)
# Only for QTBUG-86533: link the QtNetwork that was built, when
# QtSerialBus links it (feature modbus-tcp).
qt_internal_extend_target(tst_qcanuniqueiddescription CONDITION TARGET Qt::Network
    LIBRARIES
        Qt::Network
)
