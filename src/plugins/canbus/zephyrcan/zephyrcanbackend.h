// Copyright (C) 2026 The Qt Company Ltd.
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#ifndef ZEPHYRCANBACKEND_H
#define ZEPHYRCANBACKEND_H

#include <QtSerialBus/qcanbusdevice.h>
#include <QtSerialBus/qcanbusdeviceinfo.h>
#include <QtSerialBus/qcanbusframe.h>

#include <QtCore/qlist.h>
#include <QtCore/qmetaobject.h>

#include <optional>

struct device;

QT_BEGIN_NAMESPACE

struct ZephyrCanShared;

// A CAN controller of Zephyr's CAN API (zephyr/drivers/can.h).
//
// Zephyr calls the receive, transmit and state callbacks in interrupt
// context. They only put what they got into ZephyrCanShared (a k_msgq for
// received frames, atomics for the rest) and submit a k_work, which wakes
// the event loop of the thread the device lives in. There the device emits
// the signals of QCanBusDevice.
//
// Several devices can be open on one controller: the first one sets the
// controller's mode and bitrates and starts it, the last one to close stops
// it, and each one has its own filters.
class ZephyrCanBackend : public QCanBusDevice
{
public:
    explicit ZephyrCanBackend(const struct device *controller, QObject *parent = nullptr);
    ~ZephyrCanBackend() override;

    static QList<QCanBusDeviceInfo> interfaces();
    static const struct device *findController(const QString &name);

    bool open() override;
    void close() override;
    void setConfigurationParameter(ConfigurationKey key, const QVariant &value) override;
    bool writeFrame(const QCanBusFrame &frame) override;
    QString interpretErrorFrame(const QCanBusFrame &errorFrame) override;
    void resetController() override;
    bool hasBusStatus() const override;
    CanBusStatus busStatus() override;
    QCanBusDeviceInfo deviceInfo() const override;

private:
    bool applyFilters();
    void removeFilters();
    bool configureController();
    void sendPending();
    void processCallbacks();
    void onAwake();

    const struct device *m_controller;
    ZephyrCanShared *m_shared = nullptr;
    QMetaObject::Connection m_awake;
    std::optional<QCanBusFrame> m_retry; // could not be queued in Zephyr yet
    int m_filterIds[2] = { -1, -1 };
    int m_lastState = -1; // enum can_state of the last state change
};

QT_END_NAMESPACE

#endif // ZEPHYRCANBACKEND_H
