// Copyright (c) Microsoft Corporation. All rights reserved.
// Copyright (c) Thor Schueler. All rights reserved.
// SPDX-License-Identifier: MIT

#include "SerialLogger.h"

/**
 * @brief Global alias for the HostLink instance, so the existing Logger.Info(...), Logger.Info_f(...),
 * Logger.Error(...), Logger.Error_f(...) and Logger.SetSpeed(...) calls keep working. All output now 
 * goes through HostLink (USB serial and Bluetooth, one mutex). New code can call HostLink::instance() directly.
 */
HostLink& Logger = HostLink::instance();
