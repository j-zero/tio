/*
 * tio - a serial device I/O tool
 *
 * A small model of a terminal screen: enough of VT100/xterm to draw what is
 * behind the overlay. It is only ever shown as a backdrop; the real terminal
 * gets the very same bytes and stays exact.
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <glib.h>

typedef struct vt vt_t;

vt_t *vt_new(int rows, int cols);
void vt_free(vt_t *vt);
void vt_resize(vt_t *vt, int rows, int cols);
void vt_feed(vt_t *vt, const char *data, size_t count);
void vt_move_cursor(vt_t *vt, int row, int col);

/* Appends sequences that draw the whole screen, from the top left, to `out`. */
void vt_render(vt_t *vt, GString *out);
