/*
 * tio - a serial device I/O tool
 *
 * The overlay menu: settings, mappings and the key commands, drawn as a box
 * in the Monokai colours on the alternate screen of the terminal.
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>

typedef enum
{
    TUI_TAB_SETTINGS,
    TUI_TAB_MAPPINGS,
    TUI_TAB_KEYS,
    TUI_TAB_END,
} tui_tab_t;

typedef enum
{
    TUI_MESSAGE_INFO,
    TUI_MESSAGE_WARNING,
} tui_message_t;

/* True while the overlay is shown. Messages of tio go into the overlay then. */
extern volatile bool tui_active;

/* Whether the overlay can be shown at all: stdout must be a terminal. */
bool tui_available(void);

void tui_open(tui_tab_t tab);

/* Opens the overlay after the prefix key: the key commands, and the next key
 * runs one. The prefix key sends itself, ctrl-space a NUL, space opens the
 * settings, Esc cancels. */
void tui_open_prefix(void);
void tui_close(void);

/* Processes keyboard input while the overlay is open. Returns the number of
 * bytes consumed; when the overlay closes, the rest belongs to tio again. */
size_t tui_input(const char *buffer, size_t count);

/* Called regularly while the overlay is open: follows the size of the
 * terminal and refreshes live values. */
void tui_tick(void);

/* What tio shall do after the overlay closed, or 0. Taking it clears it:
 * - a key command, to be run as if typed after the prefix key;
 * - the prefix key: it was pressed in the overlay and waits for its command;
 * - TUI_SEND_PREFIX: send the prefix key to the device. */
#define TUI_SEND_PREFIX ((char) 0xff)
/* - TUI_SEND_NUL: send a NUL, which ctrl-space types. */
#define TUI_SEND_NUL ((char) 0xfe)

char tui_take_command(void);

/* Before connecting: lets the user choose a serial device, or the demo board.
 * Returns the path of the device (to be freed with g_free), or NULL; NULL
 * with *demo true means the demo board, with *demo false quitting. */
char *tui_pick_device(bool *demo);

/* Shows a message in the overlay instead of printing it. */
void tui_message(tui_message_t level, const char *format, ...)
    __attribute__((format(printf, 2, 3)));
