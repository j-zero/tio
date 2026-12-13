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

/* Kept apart from tty.h: windows.h defines names such as PARITY_NONE. */
typedef struct
{
    char *path;         /* /dev/ttyS2 */
    char *name;         /* COM3 */
    char *description;  /* USB-SERIAL CH340 */
    char *driver;       /* the service, as CH341SER_A64 */
    char *info;         /* COM3 · maker · USB IDs · serial number */
    double uptime;      /* seconds since it arrived, 0 if not known */
} winport_t;

/* The serial ports Windows knows, as a list of winport_t. */
GList *windows_serial_ports(void);

#endif
