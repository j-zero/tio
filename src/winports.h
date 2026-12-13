/*
 * tio - a serial device I/O tool
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#pragma once

#ifdef __CYGWIN__

#include <glib.h>
#include "tty.h"

/* The serial ports Windows knows, as a list of device_t, newest first is
 * up to the caller. Each one with path (/dev/ttyS2), name (COM3),
 * description ("USB-SERIAL CH340"), driver (the service, as "CH341SER_A64"),
 * info (maker, USB IDs, serial number) and uptime. */
GList *windows_serial_ports(void);

#endif
