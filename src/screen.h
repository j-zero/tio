/*
 * tio - a serial device I/O tool
 *
 * The screen behind the overlay: everything tio prints goes through a pseudo
 * terminal and a model of the screen, so the overlay can be drawn on top of
 * the session while it goes on.
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>

/* Puts the model between tio and the terminal. Call once stdin and stdout
 * are configured and before other threads print. Returns false if stdout is
 * no terminal or something failed; tio then prints directly as before. */
bool screen_start(void);

/* Whether the output goes through the model. */
bool screen_active(void);

/* The terminal: where the overlay draws. */
int screen_terminal_fd(void);

/* The overlay opens: the session moves to the alternate screen of the
 * terminal, the output of tio is kept for later. */
void screen_overlay_begin(void);

/* Draws the session as the model has it, then `overlay` on top. */
void screen_overlay_draw(const char *overlay, size_t length);

/* The overlay closes: back to the session, with what came meanwhile. */
void screen_overlay_end(void);

/* Whether the session changed since the last draw. */
bool screen_changed(void);
