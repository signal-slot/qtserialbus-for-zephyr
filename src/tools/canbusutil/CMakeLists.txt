# Copyright (C) 2022 The Qt Company Ltd.
# SPDX-License-Identifier: BSD-3-Clause

#####################################################################
## canbusutil Tool:
#####################################################################

qt_internal_add_app(canbusutil
    TARGET_DESCRIPTION "Qt CAN Bus Util"
    SOURCES
        canbusutil.cpp canbusutil.h
        main.cpp
        readtask.cpp readtask.h
        sigtermhandler.cpp sigtermhandler.h
    LIBRARIES
        Qt::SerialBus
)
# Only for QTBUG-86533: link the QtNetwork that was built, when
# QtSerialBus links it (feature modbus-tcp).
qt_internal_extend_target(canbusutil CONDITION TARGET Qt::Network
    LIBRARIES
        Qt::Network
)
set_target_properties(canbusutil PROPERTIES WIN32_EXECUTABLE FALSE)
