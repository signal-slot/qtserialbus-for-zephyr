// Copyright (C) 2026 The Qt Company Ltd.
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#ifndef ZEPHYRCAN_DEVICES_H
#define ZEPHYRCAN_DEVICES_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

struct device;

// Stores up to max ready CAN controllers in out and returns how many there
// are (which can be more than max).
size_t qzephyrcan_devices(const struct device **out, size_t max);

#ifdef __cplusplus
}
#endif

#endif // ZEPHYRCAN_DEVICES_H
