// Copyright (C) 2026 The Qt Company Ltd.
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "zephyrcanbackend.h"
#include "zephyrcan_devices.h"

#include <QtCore/qabstracteventdispatcher.h>
#include <QtCore/qloggingcategory.h>
#include <QtCore/qthread.h>
#include <QtCore/qtimer.h>

#include <zephyr/drivers/can.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/slist.h>

#include <cerrno>
#include <cstring>

QT_BEGIN_NAMESPACE

Q_DECLARE_LOGGING_CATEGORY(QT_CANBUS_PLUGINS_ZEPHYRCAN)

// Received frames wait here until the event loop runs. A frame that finds
// the queue full is lost and counted (QCanBusDevice::ReadError).
#ifdef CONFIG_QT_CANBUS_RX_QUEUE_LEN
static constexpr size_t RxQueueLen = CONFIG_QT_CANBUS_RX_QUEUE_LEN;
#else
static constexpr size_t RxQueueLen = 64;
#endif
// Frames handed to can_send() whose transmit callback has not come yet.
static constexpr int TxSlots = 8;
// Filters of RawFilterKey. They are checked in the receive callback; see
// applyFilters() for the controller's own filters.
static constexpr int MaxFilters = 16;
// Controllers that can be open at the same time.
static constexpr int MaxControllers = 8;
// The controller modes UserKey may add (CanFdKey sets CAN_MODE_FD).
static constexpr can_mode_t UserModes = CAN_MODE_LOOPBACK | CAN_MODE_LISTENONLY
        | CAN_MODE_ONE_SHOT | CAN_MODE_3_SAMPLES | CAN_MODE_MANUAL_RECOVERY;

namespace {

struct RxItem
{
    struct can_frame frame;
    int64_t uptimeUs;
    uint8_t localEcho;
};

struct SoftFilter
{
    uint32_t id;
    uint32_t mask;
    uint8_t formats; // bit 0: base, bit 1: extended
    uint8_t types;   // bit 0: data frames, bit 1: remote request frames
};

enum SlotState : atomic_val_t { SlotFree, SlotInFlight, SlotDone };

} // namespace

struct ZephyrCanShared;

struct ZephyrCanTxSlot
{
    struct can_frame frame;
    ZephyrCanShared *owner;
    atomic_t state;
    int error;
};

// What the callbacks of Zephyr touch. It is not a QObject: the callbacks run
// in interrupt context and use only Zephyr's interrupt-safe calls.
struct ZephyrCanShared
{
    const struct device *controller;
    sys_snode_t node; // in s_open while the device is open
    struct k_msgq rxQueue;
    alignas(8) char rxBuffer[RxQueueLen * sizeof(RxItem)];
    atomic_t rxLost;
    ZephyrCanTxSlot tx[TxSlots];
    struct can_state_change_callback stateCallback;
    atomic_t state;
    atomic_t stateChanged;
    atomic_t pending;
    atomic_t loopbackToOthers; // LoopbackKey
    // CAN_MODE_LOOPBACK: the controller itself gives every filter the frames
    // sent, as a bus gives them to the other nodes, so neither LoopbackKey
    // nor ReceiveOwnKey adds a copy.
    atomic_t controllerLoopback;
    struct k_work wake;
    atomic_ptr_t dispatcher; // QAbstractEventDispatcher *
    // Read by the receive callback; changed only while this device has no
    // filter in the controller (applyFilters()).
    SoftFilter filters[MaxFilters];
    int filterCount;
    bool acceptAll;
};

namespace {

// The controllers in use: who started them and with which settings.
struct ControllerUse
{
    const struct device *controller;
    int users;
    can_mode_t mode;
    uint32_t bitrate;     // 0: as the devicetree sets it
    uint32_t dataBitrate; // 0: as the devicetree sets it
};

struct k_spinlock s_lock;
sys_slist_t s_open = SYS_SLIST_STATIC_INIT(&s_open);
ControllerUse s_uses[MaxControllers];

void wakeHandler(struct k_work *work)
{
    auto *shared = CONTAINER_OF(work, ZephyrCanShared, wake);
    if (auto *dispatcher = static_cast<QAbstractEventDispatcher *>(atomic_ptr_get(&shared->dispatcher)))
        dispatcher->wakeUp();
}

void markPending(ZephyrCanShared *shared)
{
    atomic_set(&shared->pending, 1);
    k_work_submit(&shared->wake);
}

bool accepts(const ZephyrCanShared *shared, const struct can_frame *frame)
{
    if (shared->acceptAll)
        return true;
    const uint8_t format = (frame->flags & CAN_FRAME_IDE) ? 2 : 1;
    const uint8_t type = (frame->flags & CAN_FRAME_RTR) ? 2 : 1;
    for (int i = 0; i < shared->filterCount; ++i) {
        const SoftFilter &f = shared->filters[i];
        if ((f.formats & format) && (f.types & type) && (frame->id & f.mask) == (f.id & f.mask))
            return true;
    }
    return false;
}

void putReceived(ZephyrCanShared *shared, const struct can_frame *frame, bool localEcho)
{
    RxItem item;
    item.frame = *frame;
    item.uptimeUs = k_ticks_to_us_floor64(k_uptime_ticks());
    item.localEcho = localEcho ? 1 : 0;
    if (k_msgq_put(&shared->rxQueue, &item, K_NO_WAIT) != 0)
        atomic_inc(&shared->rxLost);
    markPending(shared);
}

void rxCallback(const struct device *, struct can_frame *frame, void *userData)
{
    auto *shared = static_cast<ZephyrCanShared *>(userData);
    if (accepts(shared, frame))
        putReceived(shared, frame, false);
}

void txCallback(const struct device *controller, int error, void *userData)
{
    auto *slot = static_cast<ZephyrCanTxSlot *>(userData);
    ZephyrCanShared *shared = slot->owner;
    slot->error = error;
    // LoopbackKey: the other devices open on this controller see the frame,
    // as they would see it from another node of the bus.
    if (error == 0 && atomic_get(&shared->loopbackToOthers) && !atomic_get(&shared->controllerLoopback)) {
        k_spinlock_key_t key = k_spin_lock(&s_lock);
        sys_snode_t *node;
        SYS_SLIST_FOR_EACH_NODE(&s_open, node) {
            auto *other = CONTAINER_OF(node, ZephyrCanShared, node);
            if (other != shared && other->controller == controller && accepts(other, &slot->frame))
                putReceived(other, &slot->frame, true);
        }
        k_spin_unlock(&s_lock, key);
    }
    atomic_set(&slot->state, SlotDone);
    markPending(shared);
}

void stateCallback(const struct device *, struct can_state_change_callback *callback,
                   enum can_state state, struct can_bus_err_cnt)
{
    auto *shared = CONTAINER_OF(callback, ZephyrCanShared, stateCallback);
    atomic_set(&shared->state, state);
    atomic_set(&shared->stateChanged, 1);
    markPending(shared);
}

bool anyInFlight(ZephyrCanShared *shared)
{
    for (ZephyrCanTxSlot &slot : shared->tx) {
        if (atomic_get(&slot.state) == SlotInFlight)
            return true;
    }
    return false;
}

QString errnoText(int ret)
{
    switch (-ret) {
    case ENETDOWN: return QStringLiteral("the controller is stopped");
    case ENETUNREACH: return QStringLiteral("the controller is bus off");
    case EBUSY: return QStringLiteral("the controller is busy");
    case EIO: return QStringLiteral("the transmission failed");
    case EINVAL: return QStringLiteral("invalid argument");
    case ENOTSUP: return QStringLiteral("not supported by the controller");
    case ENOSYS: return QStringLiteral("not implemented by the driver");
    case ENOSPC: return QStringLiteral("no free filter in the controller");
    default: return QStringLiteral("error %1").arg(-ret);
    }
}

void toZephyr(const QCanBusFrame &frame, struct can_frame *out)
{
    std::memset(out, 0, sizeof(*out));
    out->id = frame.frameId();
    if (frame.hasExtendedFrameFormat())
        out->flags |= CAN_FRAME_IDE;
    if (frame.frameType() == QCanBusFrame::RemoteRequestFrame)
        out->flags |= CAN_FRAME_RTR;
    if (frame.hasFlexibleDataRateFormat())
        out->flags |= CAN_FRAME_FDF;
    if (frame.hasBitrateSwitch())
        out->flags |= CAN_FRAME_BRS;
    const QByteArray payload = frame.payload();
    // A CAN FD payload of a length no DLC has (9 to 11 bytes, ...) goes out
    // in the next longer frame, padded with zeros.
    out->dlc = can_bytes_to_dlc(uint8_t(payload.size()));
    if (!(out->flags & CAN_FRAME_RTR))
        std::memcpy(out->data, payload.constData(), size_t(payload.size()));
}

QCanBusFrame fromZephyr(const struct can_frame &in, int64_t uptimeUs, bool localEcho)
{
    const bool remote = in.flags & CAN_FRAME_RTR;
    const QByteArray payload = remote ? QByteArray()
            : QByteArray(reinterpret_cast<const char *>(in.data), can_dlc_to_bytes(in.dlc));
    QCanBusFrame frame(in.id, payload);
    frame.setExtendedFrameFormat(in.flags & CAN_FRAME_IDE);
    if (remote)
        frame.setFrameType(QCanBusFrame::RemoteRequestFrame);
    frame.setFlexibleDataRateFormat(in.flags & CAN_FRAME_FDF);
    frame.setBitrateSwitch(in.flags & CAN_FRAME_BRS);
    frame.setErrorStateIndicator(in.flags & CAN_FRAME_ESI);
    frame.setTimeStamp(QCanBusFrame::TimeStamp::fromMicroSeconds(uptimeUs));
    frame.setLocalEcho(localEcho);
    return frame;
}

ControllerUse *findUse(const struct device *controller)
{
    for (ControllerUse &use : s_uses) {
        if (use.users > 0 && use.controller == controller)
            return &use;
    }
    return nullptr;
}

int controllerUsers(const struct device *controller)
{
    k_spinlock_key_t key = k_spin_lock(&s_lock);
    const ControllerUse *use = findUse(controller);
    const int users = use ? use->users : 0;
    k_spin_unlock(&s_lock, key);
    return users;
}

// Returns true when this was the last user, who stops the controller.
bool releaseUse(const struct device *controller)
{
    k_spinlock_key_t key = k_spin_lock(&s_lock);
    ControllerUse *use = findUse(controller);
    const bool last = use && --use->users == 0;
    k_spin_unlock(&s_lock, key);
    return last;
}

} // namespace

ZephyrCanBackend::ZephyrCanBackend(const struct device *controller, QObject *parent)
    : QCanBusDevice(parent), m_controller(controller)
{
    // The defaults of the socketcan plugin.
    QCanBusDevice::setConfigurationParameter(LoopbackKey, true);
    QCanBusDevice::setConfigurationParameter(ReceiveOwnKey, false);
    QCanBusDevice::setConfigurationParameter(
            ErrorFilterKey, QVariant::fromValue(QCanBusFrame::FrameErrors(QCanBusFrame::AnyError)));
    QCanBusDevice::setConfigurationParameter(CanFdKey, false);
}

ZephyrCanBackend::~ZephyrCanBackend()
{
    if (m_shared)
        close();
}

QList<QCanBusDeviceInfo> ZephyrCanBackend::interfaces()
{
    const struct device *controllers[MaxControllers];
    const size_t count = qMin(qzephyrcan_devices(controllers, MaxControllers), size_t(MaxControllers));
    QList<QCanBusDeviceInfo> result;
    for (size_t i = 0; i < count; ++i) {
        can_mode_t capabilities = 0;
        can_get_capabilities(controllers[i], &capabilities);
        result.append(createDeviceInfo(QStringLiteral("zephyrcan"),
                                       QString::fromLatin1(controllers[i]->name), QString(),
                                       QStringLiteral("Zephyr CAN controller"), QString(), 0,
                                       false, capabilities & CAN_MODE_FD));
    }
    return result;
}

const struct device *ZephyrCanBackend::findController(const QString &name)
{
    const struct device *controllers[MaxControllers];
    const size_t count = qMin(qzephyrcan_devices(controllers, MaxControllers), size_t(MaxControllers));
    for (size_t i = 0; i < count; ++i) {
        if (name == QLatin1StringView(controllers[i]->name))
            return controllers[i];
    }
    return nullptr;
}

QCanBusDeviceInfo ZephyrCanBackend::deviceInfo() const
{
    can_mode_t capabilities = 0;
    can_get_capabilities(m_controller, &capabilities);
    return createDeviceInfo(QStringLiteral("zephyrcan"), QString::fromLatin1(m_controller->name),
                            QString(), QStringLiteral("Zephyr CAN controller"), QString(), 0,
                            false, capabilities & CAN_MODE_FD);
}

bool ZephyrCanBackend::open()
{
    if (!device_is_ready(m_controller)) {
        setError(tr("The CAN controller %1 is not ready.").arg(QLatin1StringView(m_controller->name)),
                 ConnectionError);
        return false;
    }
    QAbstractEventDispatcher *dispatcher = QAbstractEventDispatcher::instance(thread());
    if (!dispatcher) {
        setError(tr("The thread of the device has no event dispatcher."), ConnectionError);
        return false;
    }

    m_shared = new ZephyrCanShared{};
    m_shared->controller = m_controller;
    k_msgq_init(&m_shared->rxQueue, m_shared->rxBuffer, sizeof(RxItem), RxQueueLen);
    k_work_init(&m_shared->wake, wakeHandler);
    for (ZephyrCanTxSlot &slot : m_shared->tx)
        slot.owner = m_shared;
    atomic_ptr_set(&m_shared->dispatcher, dispatcher);
    atomic_set(&m_shared->loopbackToOthers, configurationParameter(LoopbackKey).toBool());

    if (!configureController()) {
        delete m_shared;
        m_shared = nullptr;
        return false;
    }

    can_init_state_change_callback(&m_shared->stateCallback, stateCallback);
    const int ret = can_add_state_change_callback(m_controller, &m_shared->stateCallback);
    if (ret != 0)
        qCWarning(QT_CANBUS_PLUGINS_ZEPHYRCAN, "%s: no bus state changes: %s",
                  m_controller->name, qPrintable(errnoText(ret)));

    k_spinlock_key_t key = k_spin_lock(&s_lock);
    sys_slist_append(&s_open, &m_shared->node);
    k_spin_unlock(&s_lock, key);

    m_awake = connect(dispatcher, &QAbstractEventDispatcher::awake, this, [this] { onAwake(); });

    if (!applyFilters()) {
        close();
        return false;
    }
    setState(ConnectedState);
    return true;
}

void ZephyrCanBackend::close()
{
    if (!m_shared) {
        setState(UnconnectedState);
        return;
    }
    disconnect(m_awake);
    removeFilters();
    can_remove_state_change_callback(m_controller, &m_shared->stateCallback);
    k_spinlock_key_t key = k_spin_lock(&s_lock);
    sys_slist_find_and_remove(&s_open, &m_shared->node);
    k_spin_unlock(&s_lock, key);

    // The last user stops the controller, which ends every pending
    // transmission (its callback gets -ENETDOWN). Frames of this device that
    // another user's running controller still holds get up to a second.
    if (releaseUse(m_controller))
        can_stop(m_controller);
    for (int i = 0; i < 1000 && anyInFlight(m_shared); ++i)
        k_msleep(1);

    atomic_ptr_set(&m_shared->dispatcher, nullptr);
    struct k_work_sync sync;
    k_work_cancel_sync(&m_shared->wake, &sync);
    if (anyInFlight(m_shared)) {
        // Zephyr cannot take a single frame back, and its callback will come
        // into this memory, so it is not freed.
        qCWarning(QT_CANBUS_PLUGINS_ZEPHYRCAN,
                  "%s: closed with frames still queued in the controller; keeping their memory",
                  m_controller->name);
    } else {
        delete m_shared;
    }
    m_shared = nullptr;
    m_retry.reset();
    setState(UnconnectedState);
}

// The first device to open a controller sets its mode and bitrates and
// starts it. Another device may open it only with the same settings.
bool ZephyrCanBackend::configureController()
{
    can_mode_t mode = can_mode_t(configurationParameter(UserKey).toUInt()) & UserModes;
    if (configurationParameter(CanFdKey).toBool())
        mode |= CAN_MODE_FD;
    const uint32_t bitrate = configurationParameter(BitRateKey).toUInt();
    const uint32_t dataBitrate = configurationParameter(DataBitRateKey).toUInt();

    k_spinlock_key_t key = k_spin_lock(&s_lock);
    if (ControllerUse *use = findUse(m_controller)) {
        const bool same = use->mode == mode && (bitrate == 0 || bitrate == use->bitrate)
                && (dataBitrate == 0 || dataBitrate == use->dataBitrate);
        if (same)
            ++use->users;
        atomic_set(&m_shared->controllerLoopback, (mode & CAN_MODE_LOOPBACK) != 0);
        k_spin_unlock(&s_lock, key);
        if (!same) {
            setError(tr("The CAN controller %1 is open with other settings.")
                             .arg(QLatin1StringView(m_controller->name)),
                     ConfigurationError);
        }
        return same;
    }
    ControllerUse *use = nullptr;
    for (ControllerUse &candidate : s_uses) {
        if (candidate.users == 0) {
            use = &candidate;
            break;
        }
    }
    if (use)
        *use = ControllerUse{ m_controller, 1, mode, bitrate, dataBitrate };
    k_spin_unlock(&s_lock, key);
    if (!use) {
        setError(tr("Too many CAN controllers are open."), ConnectionError);
        return false;
    }

    auto fail = [&](const QString &what, int ret) {
        releaseUse(m_controller);
        setError(tr("Cannot %1 of the CAN controller %2: %3")
                         .arg(what, QLatin1StringView(m_controller->name), errnoText(ret)),
                 ConnectionError);
        return false;
    };
    int ret = can_stop(m_controller);
    if (ret != 0 && ret != -EALREADY)
        return fail(tr("stop"), ret);
    ret = can_set_mode(m_controller, mode);
    if (ret != 0)
        return fail(tr("set the mode %1").arg(mode), ret);
    if (bitrate != 0) {
        ret = can_set_bitrate(m_controller, bitrate);
        if (ret != 0)
            return fail(tr("set the bitrate %1").arg(bitrate), ret);
    }
    if (dataBitrate != 0 && (mode & CAN_MODE_FD)) {
#ifdef CONFIG_CAN_FD_MODE
        ret = can_set_bitrate_data(m_controller, dataBitrate);
#else
        ret = -ENOTSUP;
#endif
        if (ret != 0)
            return fail(tr("set the data bitrate %1").arg(dataBitrate), ret);
    }
    ret = can_start(m_controller);
    if (ret != 0 && ret != -EALREADY)
        return fail(tr("start"), ret);
    atomic_set(&m_shared->controllerLoopback, (mode & CAN_MODE_LOOPBACK) != 0);
    return true;
}

// RawFilterKey is checked in the receive callback, exactly as Qt documents
// it. In the controller, one filter of RawFilterKey is set as it is; with
// several, a frame could match more than one and come twice, so the
// controller passes every frame of the formats asked for.
bool ZephyrCanBackend::applyFilters()
{
    removeFilters();

    const QVariant value = configurationParameter(RawFilterKey);
    m_shared->acceptAll = !value.isValid();
    m_shared->filterCount = 0;
    if (value.isValid()) {
        const auto filters = value.value<QList<QCanBusDevice::Filter>>();
        if (filters.size() > MaxFilters) {
            setError(tr("At most %1 filters are supported.").arg(MaxFilters), ConfigurationError);
            return false;
        }
        for (const QCanBusDevice::Filter &f : filters) {
            SoftFilter &soft = m_shared->filters[m_shared->filterCount++];
            soft.id = f.frameId;
            soft.mask = f.frameIdMask;
            soft.formats = uint8_t(f.format & QCanBusDevice::Filter::MatchBaseAndExtendedFormat);
            switch (f.type) {
            case QCanBusFrame::InvalidFrame: soft.types = 3; break;
            case QCanBusFrame::DataFrame: soft.types = 1; break;
            case QCanBusFrame::RemoteRequestFrame: soft.types = 2; break;
            default: soft.types = 0; break; // error frames come from the bus state
            }
        }
    }

    uint8_t formats = 0;
    struct can_filter only = {};
    if (m_shared->acceptAll) {
        formats = 3;
    } else if (m_shared->filterCount == 1) {
        formats = m_shared->filters[0].formats;
        only.id = m_shared->filters[0].id;
        only.mask = m_shared->filters[0].mask;
    } else {
        for (int i = 0; i < m_shared->filterCount; ++i)
            formats |= m_shared->filters[i].formats;
    }
    for (int i = 0; i < 2; ++i) {
        if (!(formats & (1 << i)))
            continue;
        const uint32_t idMask = i == 0 ? CAN_STD_ID_MASK : CAN_EXT_ID_MASK;
        struct can_filter filter = {};
        filter.id = only.id & only.mask & idMask;
        filter.mask = only.mask & idMask;
        filter.flags = i == 0 ? 0 : CAN_FILTER_IDE;
        const int id = can_add_rx_filter(m_controller, rxCallback, m_shared, &filter);
        if (id < 0) {
            setError(tr("Cannot set a receive filter: %1").arg(errnoText(id)), ConfigurationError);
            removeFilters();
            return false;
        }
        m_filterIds[i] = id;
    }
    return true;
}

void ZephyrCanBackend::removeFilters()
{
    for (int &id : m_filterIds) {
        if (id >= 0)
            can_remove_rx_filter(m_controller, id);
        id = -1;
    }
}

void ZephyrCanBackend::setConfigurationParameter(ConfigurationKey key, const QVariant &value)
{
    switch (key) {
    case RawFilterKey:
        if (value.isValid() && !value.canConvert<QList<QCanBusDevice::Filter>>()) {
            setError(tr("RawFilterKey needs a QList<QCanBusDevice::Filter>."), ConfigurationError);
            return;
        }
        break;
    case UserKey:
        if ((value.toUInt() & ~UserModes) != 0) {
            setError(tr("UserKey takes Zephyr's CAN_MODE_LOOPBACK, CAN_MODE_LISTENONLY, "
                        "CAN_MODE_ONE_SHOT, CAN_MODE_3_SAMPLES and CAN_MODE_MANUAL_RECOVERY only."),
                     ConfigurationError);
            return;
        }
        break;
    case ErrorFilterKey:
    case LoopbackKey:
    case ReceiveOwnKey:
    case BitRateKey:
    case DataBitRateKey:
    case CanFdKey:
        break;
    default:
        setError(tr("Unsupported configuration key: %1").arg(key), ConfigurationError);
        return;
    }

    if (state() == ConnectedState
        && (key == BitRateKey || key == DataBitRateKey || key == CanFdKey || key == UserKey)
        && controllerUsers(m_controller) > 1) {
        setError(tr("Cannot change the CAN controller %1 while other devices use it.")
                         .arg(QLatin1StringView(m_controller->name)),
                 ConfigurationError);
        return;
    }

    QCanBusDevice::setConfigurationParameter(key, value);
    if (state() != ConnectedState)
        return;

    switch (key) {
    case RawFilterKey:
        applyFilters();
        break;
    case LoopbackKey:
        atomic_set(&m_shared->loopbackToOthers, value.toBool());
        break;
    case BitRateKey:
    case DataBitRateKey:
    case CanFdKey:
    case UserKey:
        // The only user: stop the controller and start it again with the
        // new settings.
        releaseUse(m_controller);
        if (!configureController())
            close();
        break;
    default:
        break;
    }
}

bool ZephyrCanBackend::writeFrame(const QCanBusFrame &frame)
{
    if (state() != ConnectedState) {
        setError(tr("Cannot write frame as the device is not connected."), OperationError);
        return false;
    }
    if (!frame.isValid()) {
        setError(tr("Cannot write invalid QCanBusFrame"), WriteError);
        return false;
    }
    if (frame.frameType() != QCanBusFrame::DataFrame
        && frame.frameType() != QCanBusFrame::RemoteRequestFrame) {
        setError(tr("Cannot write a frame of type %1.").arg(frame.frameType()), WriteError);
        return false;
    }
    if (frame.hasFlexibleDataRateFormat() && !configurationParameter(CanFdKey).toBool()) {
        setError(tr("Cannot write CAN FD frame because CAN FD option is not enabled."), WriteError);
        return false;
    }
    enqueueOutgoingFrame(frame);
    sendPending();
    return true;
}

// Hands queued frames to Zephyr while it takes them. A frame it cannot take
// yet (-EAGAIN: its transmit queue is full) is tried again when one of this
// device's frames is sent, or after a millisecond when none is on the way.
void ZephyrCanBackend::sendPending()
{
    while (m_shared && (m_retry || hasOutgoingFrames())) {
        ZephyrCanTxSlot *slot = nullptr;
        for (ZephyrCanTxSlot &candidate : m_shared->tx) {
            if (atomic_get(&candidate.state) == SlotFree) {
                slot = &candidate;
                break;
            }
        }
        if (!slot)
            return; // processCallbacks() goes on when a slot is free
        const QCanBusFrame frame = m_retry ? *m_retry : dequeueOutgoingFrame();
        m_retry.reset();
        toZephyr(frame, &slot->frame);
        atomic_set(&slot->state, SlotInFlight);
        const int ret = can_send(m_controller, &slot->frame, K_NO_WAIT, txCallback, slot);
        if (ret == 0)
            continue;
        atomic_set(&slot->state, SlotFree);
        if (ret == -EAGAIN) {
            m_retry = frame;
            if (!anyInFlight(m_shared))
                QTimer::singleShot(1, this, [this] { sendPending(); });
            return;
        }
        setError(tr("Cannot write frame: %1").arg(errnoText(ret)), WriteError);
    }
}

void ZephyrCanBackend::onAwake()
{
    // awake() is emitted inside the dispatcher; the signals of this device
    // are emitted from a queued call instead, as from any other event.
    if (m_shared && atomic_clear(&m_shared->pending))
        QMetaObject::invokeMethod(this, [this] { processCallbacks(); }, Qt::QueuedConnection);
}

void ZephyrCanBackend::processCallbacks()
{
    if (!m_shared)
        return;

    QList<QCanBusFrame> received;
    RxItem item;
    while (k_msgq_get(&m_shared->rxQueue, &item, K_NO_WAIT) == 0)
        received.append(fromZephyr(item.frame, item.uptimeUs, item.localEcho));

    const bool receiveOwn = configurationParameter(ReceiveOwnKey).toBool()
            && !atomic_get(&m_shared->controllerLoopback);
    qint64 written = 0;
    int writeError = 0;
    for (ZephyrCanTxSlot &slot : m_shared->tx) {
        if (atomic_get(&slot.state) != SlotDone)
            continue;
        if (slot.error == 0) {
            ++written;
            if (receiveOwn)
                received.append(fromZephyr(slot.frame, k_ticks_to_us_floor64(k_uptime_ticks()), true));
        } else {
            writeError = slot.error;
        }
        atomic_set(&slot.state, SlotFree);
    }

    if (atomic_clear(&m_shared->stateChanged)) {
        const auto errors = configurationParameter(ErrorFilterKey).value<QCanBusFrame::FrameErrors>();
        const auto state = static_cast<enum can_state>(atomic_get(&m_shared->state));
        QCanBusFrame::FrameError error = QCanBusFrame::NoError;
        if (state == CAN_STATE_BUS_OFF)
            error = QCanBusFrame::BusOffError;
        else if (state == CAN_STATE_ERROR_WARNING || state == CAN_STATE_ERROR_PASSIVE)
            error = QCanBusFrame::ControllerError;
        else if (state == CAN_STATE_ERROR_ACTIVE && m_lastState == CAN_STATE_BUS_OFF)
            error = QCanBusFrame::ControllerRestartError;
        m_lastState = state;
        if (error != QCanBusFrame::NoError && (errors & error)) {
            // Byte 0 of the payload is Zephyr's enum can_state.
            QCanBusFrame errorFrame(QCanBusFrame::ErrorFrame);
            errorFrame.setError(error);
            errorFrame.setPayload(QByteArray(1, char(state)));
            errorFrame.setTimeStamp(
                    QCanBusFrame::TimeStamp::fromMicroSeconds(k_ticks_to_us_floor64(k_uptime_ticks())));
            received.append(errorFrame);
        }
    }

    if (!received.isEmpty())
        enqueueReceivedFrames(received);
    if (written > 0)
        emit framesWritten(written);
    if (writeError != 0)
        setError(tr("Cannot write frame: %1").arg(errnoText(writeError)), WriteError);
    if (const atomic_val_t lost = atomic_clear(&m_shared->rxLost)) {
        setError(tr("%1 received frames were lost: the receive queue was full.").arg(lost),
                 ReadError);
    }
    sendPending();
}

QString ZephyrCanBackend::interpretErrorFrame(const QCanBusFrame &errorFrame)
{
    if (errorFrame.frameType() != QCanBusFrame::ErrorFrame)
        return QString();
    const QByteArray payload = errorFrame.payload();
    const int state = payload.isEmpty() ? -1 : uchar(payload.at(0));
    switch (errorFrame.error()) {
    case QCanBusFrame::BusOffError:
        return tr("The CAN controller is bus off.");
    case QCanBusFrame::ControllerRestartError:
        return tr("The CAN controller is back from bus off.");
    case QCanBusFrame::ControllerError:
        if (state == CAN_STATE_ERROR_PASSIVE)
            return tr("The CAN controller is error passive.");
        if (state == CAN_STATE_ERROR_WARNING)
            return tr("The CAN controller reached the error warning limit.");
        return tr("CAN controller error.");
    default:
        return QString();
    }
}

void ZephyrCanBackend::resetController()
{
#ifdef CONFIG_CAN_MANUAL_RECOVERY_MODE
    if (configurationParameter(UserKey).toUInt() & CAN_MODE_MANUAL_RECOVERY) {
        const int ret = can_recover(m_controller, K_MSEC(100));
        if (ret != 0)
            setError(tr("Cannot recover the CAN controller: %1").arg(errnoText(ret)), OperationError);
        return;
    }
#endif
    if (controllerUsers(m_controller) > 1) {
        setError(tr("Cannot reset the CAN controller %1 while other devices use it.")
                         .arg(QLatin1StringView(m_controller->name)),
                 OperationError);
        return;
    }
    can_stop(m_controller);
    const int ret = can_start(m_controller);
    if (ret != 0)
        setError(tr("Cannot start the CAN controller: %1").arg(errnoText(ret)), OperationError);
}

bool ZephyrCanBackend::hasBusStatus() const
{
    return true;
}

QCanBusDevice::CanBusStatus ZephyrCanBackend::busStatus()
{
    enum can_state state;
    if (can_get_state(m_controller, &state, nullptr) != 0)
        return CanBusStatus::Unknown;
    switch (state) {
    case CAN_STATE_ERROR_ACTIVE: return CanBusStatus::Good;
    case CAN_STATE_ERROR_WARNING: return CanBusStatus::Warning;
    case CAN_STATE_ERROR_PASSIVE: return CanBusStatus::Error;
    case CAN_STATE_BUS_OFF: return CanBusStatus::BusOff;
    default: return CanBusStatus::Unknown;
    }
}

QT_END_NAMESPACE
