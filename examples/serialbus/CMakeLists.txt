# Copyright (C) 2022 The Qt Company Ltd.
# SPDX-License-Identifier: LicenseRef-Qt-Commercial OR BSD-3-Clause

# The examples find QtNetwork, and the Modbus ones use Modbus TCP.
if(TARGET Qt::Widgets AND TARGET Qt::Network)
    qt_internal_add_example(can)
    add_subdirectory(modbus)
endif()
