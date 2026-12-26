// Copyright (C) 2026 The Qt Company Ltd.
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

// The QCanBus plugin "zephyrcan": the CAN controllers of Zephyr's CAN API.
//
// It needs Zephyr's headers, which the build of Qt for Zephyr (Stage 1) does
// not have, so qtserialbus's CMake does not build it. The Zephyr module of
// qt-zephyr-port compiles these files into the firmware (Stage 2), with
// moc run on this file, and imports the plugin (Q_IMPORT_PLUGIN).
//
// An interface name is the name of a Zephyr device (struct device::name),
// for example "can_loopback0". Beyond the keys of QCanBusDevice, UserKey adds
// Zephyr controller modes: a bitwise OR of CAN_MODE_LOOPBACK,
// CAN_MODE_LISTENONLY, CAN_MODE_ONE_SHOT, CAN_MODE_3_SAMPLES and
// CAN_MODE_MANUAL_RECOVERY (CanFdKey sets CAN_MODE_FD).
//
// LoopbackKey (on by default, as with socketcan) gives the frames a device
// sent to the other devices open on the same controller, and ReceiveOwnKey
// gives them to the device itself, marked as local echo. With
// CAN_MODE_LOOPBACK the controller already gives every filter the frames
// sent, so then neither adds a copy.

#include "zephyrcanbackend.h"

#include <QtSerialBus/qcanbus.h>
#include <QtSerialBus/qcanbusdevice.h>
#include <QtSerialBus/qcanbusfactory.h>

#include <QtCore/qloggingcategory.h>

QT_BEGIN_NAMESPACE

Q_LOGGING_CATEGORY(QT_CANBUS_PLUGINS_ZEPHYRCAN, "qt.canbus.plugins.zephyrcan")

class ZephyrCanBusPlugin : public QObject, public QCanBusFactory
{
    Q_OBJECT
    Q_PLUGIN_METADATA(IID "org.qt-project.Qt.QCanBusFactory" FILE "plugin.json")
    Q_INTERFACES(QCanBusFactory)

public:
    QList<QCanBusDeviceInfo> availableDevices(QString *errorMessage) const override
    {
        if (errorMessage)
            errorMessage->clear();
        return ZephyrCanBackend::interfaces();
    }

    QCanBusDevice *createDevice(const QString &interfaceName, QString *errorMessage) const override
    {
        const struct device *controller = ZephyrCanBackend::findController(interfaceName);
        if (!controller) {
            if (errorMessage)
                *errorMessage = tr("No ready Zephyr CAN controller is named %1.").arg(interfaceName);
            return nullptr;
        }
        if (errorMessage)
            errorMessage->clear();
        return new ZephyrCanBackend(controller);
    }
};

QT_END_NAMESPACE

#include "main.moc"
