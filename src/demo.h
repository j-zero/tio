/*
 * tio - a serial device I/O tool
 *
 * The demo board: a simulated device on a pseudo terminal.
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 */

#pragma once

/* Creates the pseudo terminal and starts the board. Returns the path of the
 * device to connect to. */
const char *demo_start(void);

/* tio has connected: the board boots. */
void demo_connected(void);
