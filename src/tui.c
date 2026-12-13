/*
 * tio - a serial device I/O tool
 *
 * The overlay menu: settings, mappings and the key commands, drawn as a box
 * in the Monokai colours on the alternate screen of the terminal. Only state
 * and rendering live here; tty.c owns the device and runs key commands.
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 */

#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <sys/select.h>
#include <glib.h>
#include "options.h"
#include "tty.h"
#include "log.h"
#include "theme.h"
#include "fs.h"
#include "screen.h"
#include "tui.h"

/* In tty.c; tty.h cannot name output_mode_t. */
void tty_output_mode_set(output_mode_t mode);

volatile bool tui_active = false;

/*************************************************************************/
/* Items                                                                 */
/*************************************************************************/

typedef enum
{
    ITEM_HEADING,
    ITEM_BAUDRATE,
    ITEM_DATABITS,
    ITEM_PARITY,
    ITEM_STOPBITS,
    ITEM_FLOW,
    ITEM_ECHO,
    ITEM_TIMESTAMP,
    ITEM_INPUT_MODE,
    ITEM_OUTPUT_MODE,
    ITEM_LOG,
    ITEM_DTR,
    ITEM_RTS,
    ITEM_LINE_INPUTS,
    ITEM_MAPPING,
    ITEM_COMMAND,
    ITEM_SEND_PREFIX,
    ITEM_SEND_NUL,
} item_kind_t;

typedef struct
{
    item_kind_t kind;
    const char *label;
    const char *help;
    /* Mappings: the flag, and whether termios has to learn of it. */
    bool *flag;
    bool reconfigure;
    /* Key commands: the key after the prefix key. */
    char key;
} item_t;

static const item_t settings_items[] =
{
    { ITEM_HEADING,     "SERIAL PORT",  NULL, NULL, false, 0 },
    { ITEM_BAUDRATE,    "Baud rate",    "\xe2\x86\x90\xe2\x86\x92 standard rates, Enter types any rate", NULL, false, 0 },
    { ITEM_DATABITS,    "Data bits",    "Bits per character", NULL, false, 0 },
    { ITEM_PARITY,      "Parity",       "none, odd, even, mark or space", NULL, false, 0 },
    { ITEM_STOPBITS,    "Stop bits",    "Bits after each character", NULL, false, 0 },
    { ITEM_FLOW,        "Flow control", "hard is RTS/CTS, soft is XON/XOFF", NULL, false, 0 },
    { ITEM_HEADING,     "TERMINAL",     NULL, NULL, false, 0 },
    { ITEM_ECHO,        "Local echo",   "Show what you type", NULL, false, 0 },
    { ITEM_TIMESTAMP,   "Timestamps",   "Prefix each received line with the time", NULL, false, 0 },
    { ITEM_INPUT_MODE,  "Input mode",   "normal sends keys, hex sends hex pairs, line sends on Enter", NULL, false, 0 },
    { ITEM_OUTPUT_MODE, "Output mode",  "Show received bytes as text or as hex", NULL, false, 0 },
    { ITEM_LOG,         "Log to file",  NULL, NULL, false, 0 },
    { ITEM_HEADING,     "LINES",        NULL, NULL, false, 0 },
    { ITEM_DTR,         "DTR",          "Data Terminal Ready, Enter toggles", NULL, false, 0 },
    { ITEM_RTS,         "RTS",          "Request To Send, Enter toggles", NULL, false, 0 },
    { ITEM_LINE_INPUTS, "Inputs",       NULL, NULL, false, 0 },
};

static const item_t mapping_items[] =
{
    { ITEM_HEADING, "INPUT",    NULL, NULL, false, 0 },
    { ITEM_MAPPING, "ICRNL",    "Map CR to NL (unless IGNCR is set)", &option.map_i_cr_nl, true, 0 },
    { ITEM_MAPPING, "IGNCR",    "Ignore CR", &option.map_ign_cr, true, 0 },
    { ITEM_MAPPING, "IFFESCC",  "Map FF to ESC-c", &option.map_i_ff_escc, false, 0 },
    { ITEM_MAPPING, "INLCR",    "Map NL to CR", &option.map_i_nl_cr, true, 0 },
    { ITEM_MAPPING, "INLCRNL",  "Map NL to CR-NL", &option.map_i_nl_crnl, false, 0 },
    { ITEM_MAPPING, "ICRCRNL",  "Map CR to CR-NL", &option.map_i_cr_crnl, false, 0 },
    { ITEM_MAPPING, "IMSB2LSB", "Map MSB bit order to LSB", &option.map_i_msb2lsb, false, 0 },
    { ITEM_HEADING, "OUTPUT",   NULL, NULL, false, 0 },
    { ITEM_MAPPING, "OCRNL",    "Map CR to NL", &option.map_o_cr_nl, false, 0 },
    { ITEM_MAPPING, "ODELBS",   "Map DEL to BS", &option.map_o_del_bs, false, 0 },
    { ITEM_MAPPING, "ONLCRNL",  "Map NL to CR-NL", &option.map_o_nl_crnl, false, 0 },
    { ITEM_MAPPING, "OLTU",     "Map lowercase to uppercase", &option.map_o_ltu, false, 0 },
    { ITEM_MAPPING, "ONULBRK",  "Map NUL to a break signal", &option.map_o_nulbrk, false, 0 },
    { ITEM_MAPPING, "OIGNCR",   "Ignore CR", &option.map_o_ign_cr, false, 0 },
};

static const item_t key_items[] =
{
    /* The label is made from the prefix key, see render_item(). */
    { ITEM_HEADING, NULL, NULL, NULL, false, 0 },
    { ITEM_COMMAND, "Open the menu with the settings", NULL, NULL, false, ' ' },
    { ITEM_COMMAND, "Send break",                      NULL, NULL, false, 'b' },
    { ITEM_COMMAND, "Show configuration",              NULL, NULL, false, 'c' },
    { ITEM_COMMAND, "Toggle local echo",               NULL, NULL, false, 'e' },
    { ITEM_COMMAND, "Toggle log to file",              NULL, NULL, false, 'f' },
    { ITEM_COMMAND, "Flush data I/O buffers",          NULL, NULL, false, 'F' },
    { ITEM_COMMAND, "Toggle serial port line",         NULL, NULL, false, 'g' },
    { ITEM_COMMAND, "Toggle input mode",               NULL, NULL, false, 'i' },
    { ITEM_COMMAND, "Clear screen",                    NULL, NULL, false, 'l' },
    { ITEM_COMMAND, "Show line states",                NULL, NULL, false, 'L' },
    { ITEM_COMMAND, "Change character mapping",        NULL, NULL, false, 'm' },
    { ITEM_COMMAND, "Toggle output mode",              NULL, NULL, false, 'o' },
    { ITEM_COMMAND, "Pulse serial port line",          NULL, NULL, false, 'p' },
    { ITEM_COMMAND, "Quit",                            NULL, NULL, false, 'q' },
    { ITEM_COMMAND, "Run Lua script",                  NULL, NULL, false, 'r' },
    { ITEM_COMMAND, "Execute shell command on device", NULL, NULL, false, 'R' },
    { ITEM_COMMAND, "Show statistics",                 NULL, NULL, false, 's' },
    { ITEM_COMMAND, "Toggle timestamp mode",           NULL, NULL, false, 't' },
    { ITEM_COMMAND, "Show version",                    NULL, NULL, false, 'v' },
    { ITEM_COMMAND, "Send/receive file via XMODEM",    NULL, NULL, false, 'x' },
    { ITEM_COMMAND, "Send file via YMODEM",            NULL, NULL, false, 'y' },
    { ITEM_SEND_PREFIX, "Send the prefix key itself",  NULL, NULL, false, 0 },
    { ITEM_SEND_NUL,    "Send NUL (ctrl-space opens this menu)", NULL, NULL, false, 0 },
};

typedef struct
{
    const char *name;
    const item_t *items;
    int count;
} tab_t;

static const tab_t tabs[TUI_TAB_END] =
{
    { "Settings", settings_items, G_N_ELEMENTS(settings_items) },
    { "Mappings", mapping_items,  G_N_ELEMENTS(mapping_items) },
    { "Keys",     key_items,      G_N_ELEMENTS(key_items) },
};

static const int standard_baudrates[] =
{
    300, 600, 1200, 2400, 4800, 9600, 19200, 38400, 57600, 115200, 230400,
    460800, 500000, 576000, 921600, 1000000, 1500000, 2000000, 3000000,
    4000000,
};

/*************************************************************************/
/* State                                                                 */
/*************************************************************************/

static struct
{
    tui_tab_t tab;
    int selected[TUI_TAB_END];
    bool editing;
    /* Opened by the prefix key: the next key is a command. */
    bool from_prefix;
    char edit[16];
    char message[256];
    tui_message_t level;
    char command;
    int rows, cols;
    /* What was shown last, to redraw only on a change. */
    unsigned long rx, tx;
    int lines;
    bool connected;
    gint64 drawn;
    volatile bool dirty;
    bool restore_registered;
} ui;

static bool selectable(const item_t *item)
{
    return item->kind != ITEM_HEADING && item->kind != ITEM_LINE_INPUTS;
}

static const item_t *current_item(void)
{
    return &tabs[ui.tab].items[ui.selected[ui.tab]];
}

/* Moves the selection by `step` selectable items, wrapping around. */
static void move(int step)
{
    const tab_t *tab = &tabs[ui.tab];
    int at = ui.selected[ui.tab];
    int direction = step < 0 ? -1 : 1;

    for (int n = abs(step); n > 0; n--)
    {
        do
        {
            at = (at + direction + tab->count) % tab->count;
        }
        while (!selectable(&tab->items[at]));
    }
    ui.selected[ui.tab] = at;
}

/* Puts the selection onto the first selectable item at or after `at`. */
static void settle(void)
{
    const tab_t *tab = &tabs[ui.tab];
    int at = ui.selected[ui.tab];

    for (int i = 0; i < tab->count; i++)
    {
        if (selectable(&tab->items[(at + i) % tab->count]))
        {
            ui.selected[ui.tab] = (at + i) % tab->count;
            return;
        }
    }
}

/*************************************************************************/
/* Values                                                                */
/*************************************************************************/

static int line_state(int *state)
{
    int fd = tty_device_fd();

    if (fd < 0)
    {
        return -1;
    }
    return ioctl(fd, TIOCMGET, state);
}

static char parity_letter(parity_t parity)
{
    switch (parity)
    {
        case PARITY_NONE:  return 'N';
        case PARITY_ODD:   return 'O';
        case PARITY_EVEN:  return 'E';
        case PARITY_MARK:  return 'M';
        case PARITY_SPACE: return 'S';
    }
    return '?';
}

static void human_bytes(char *buffer, size_t size, unsigned long bytes)
{
    if (bytes < 1024)
    {
        snprintf(buffer, size, "%lu B", bytes);
    }
    else if (bytes < 1024 * 1024)
    {
        snprintf(buffer, size, "%.1f KiB", bytes / 1024.0);
    }
    else
    {
        snprintf(buffer, size, "%.1f MiB", bytes / (1024.0 * 1024.0));
    }
}

/* The value of an item as text, and whether it is an on/off value that is on. */
static const char *item_value(const item_t *item, bool *on, bool *boolean)
{
    static char text[64];
    int state;

    *on = false;
    *boolean = false;

    switch (item->kind)
    {
        case ITEM_BAUDRATE:
            snprintf(text, sizeof(text), "%d", option.baudrate);
            return text;
        case ITEM_DATABITS:
            snprintf(text, sizeof(text), "%d", option.databits);
            return text;
        case ITEM_PARITY:
            return option_parity_to_string(option.parity);
        case ITEM_STOPBITS:
            snprintf(text, sizeof(text), "%d", option.stopbits);
            return text;
        case ITEM_FLOW:
            return option_flow_to_string(option.flow);
        case ITEM_ECHO:
            *boolean = true;
            *on = option.local_echo;
            return *on ? "on" : "off";
        case ITEM_TIMESTAMP:
            if (option.timestamp == TIMESTAMP_NONE)
            {
                *boolean = true;
                return "off";
            }
            return option_timestamp_format_to_string(option.timestamp);
        case ITEM_INPUT_MODE:
            return option_input_mode_to_string(option.input_mode);
        case ITEM_OUTPUT_MODE:
            return option_output_mode_to_string(option.output_mode);
        case ITEM_LOG:
            *boolean = true;
            *on = option.log;
            return *on ? "on" : "off";
        case ITEM_DTR:
        case ITEM_RTS:
            if (line_state(&state) < 0)
            {
                return "\xe2\x80\x93";
            }
            /* Like the rest of tio: a set bit is shown as LOW. */
            state &= item->kind == ITEM_DTR ? TIOCM_DTR : TIOCM_RTS;
            return state ? "low" : "high";
        case ITEM_MAPPING:
            *boolean = true;
            *on = *item->flag;
            return *on ? "on" : "off";
        default:
            return "";
    }
}

/* Whether ←→ changes the item in steps. */
static bool cycles(const item_t *item)
{
    switch (item->kind)
    {
        case ITEM_BAUDRATE:
        case ITEM_DATABITS:
        case ITEM_PARITY:
        case ITEM_STOPBITS:
        case ITEM_FLOW:
        case ITEM_TIMESTAMP:
        case ITEM_INPUT_MODE:
        case ITEM_OUTPUT_MODE:
            return true;
        default:
            return false;
    }
}

static int wrap(int value, int step, int first, int last)
{
    int count = last - first + 1;
    return first + ((value - first + step) % count + count) % count;
}

static void apply_port(void)
{
    tty_reconfigure();
    tui_message(TUI_MESSAGE_INFO, "Port set to %d %d%c%d, flow %s",
                option.baudrate, option.databits, parity_letter(option.parity),
                option.stopbits, option_flow_to_string(option.flow));
}

static void apply_port(void);

/* The next standard baud rate up or down, wrapping around; 0 if none. */
static int next_baudrate(int step)
{
    int count = G_N_ELEMENTS(standard_baudrates);
    int found = -1;

    if (step > 0)
    {
        for (int i = 0; i < count && found < 0; i++)
        {
            if (standard_baudrates[i] > option.baudrate && tty_baudrate_valid(standard_baudrates[i]))
            {
                found = standard_baudrates[i];
            }
        }
    }
    else
    {
        for (int i = count - 1; i >= 0 && found < 0; i--)
        {
            if (standard_baudrates[i] < option.baudrate && tty_baudrate_valid(standard_baudrates[i]))
            {
                found = standard_baudrates[i];
            }
        }
    }

    if (found < 0)
    {
        /* Past the end: around to the other one. */
        for (int i = 0; i < count; i++)
        {
            int at = step > 0 ? i : count - 1 - i;
            if (tty_baudrate_valid(standard_baudrates[at]))
            {
                found = standard_baudrates[at];
                break;
            }
        }
    }

    return found > 0 ? found : 0;
}

static void step_baudrate(int step)
{
    int found = next_baudrate(step);

    if (found > 0)
    {
        option.baudrate = found;
        apply_port();
    }
}

static void step_baudrate_quietly(int step)
{
    int found = next_baudrate(step);

    if (found > 0)
    {
        option.baudrate = found;
    }
}

static void toggle_log(void)
{
    if (option.log)
    {
        log_close();
        option.log = false;
    }
    else if (log_open(option.log_filename) == 0)
    {
        option.log = true;
    }
    if (ui.message[0] == 0)
    {
        tui_message(TUI_MESSAGE_INFO, "Switched log to file %s", option.log ? "on" : "off");
    }
}

static void toggle_line(int mask)
{
    int fd = tty_device_fd();

    if (fd < 0)
    {
        tui_message(TUI_MESSAGE_WARNING, "Not connected");
        return;
    }
    tty_line_toggle(fd, mask);
}

/* Changes the item by `step`; 0 means Enter or Space. */
static void change(const item_t *item, int step)
{
    int forward = step == 0 ? 1 : step;

    switch (item->kind)
    {
        case ITEM_BAUDRATE:
            if (step == 0)
            {
                ui.editing = true;
                ui.edit[0] = 0;
                return;
            }
            step_baudrate(step);
            break;
        case ITEM_DATABITS:
            option.databits = wrap(option.databits, forward, 5, 8);
            apply_port();
            break;
        case ITEM_PARITY:
            option.parity = wrap(option.parity, forward, PARITY_NONE, PARITY_SPACE);
            apply_port();
            break;
        case ITEM_STOPBITS:
            option.stopbits = wrap(option.stopbits, forward, 1, 2);
            apply_port();
            break;
        case ITEM_FLOW:
            option.flow = wrap(option.flow, forward, FLOW_NONE, FLOW_SOFT);
            apply_port();
            break;
        case ITEM_ECHO:
            option.local_echo = !option.local_echo;
            tui_message(TUI_MESSAGE_INFO, "Switched local echo %s", option.local_echo ? "on" : "off");
            break;
        case ITEM_TIMESTAMP:
            option.timestamp = wrap(option.timestamp, forward, TIMESTAMP_NONE, TIMESTAMP_END - 1);
            tui_message(TUI_MESSAGE_INFO, "Switched timestamp mode to %s",
                        option.timestamp == TIMESTAMP_NONE ? "off" : option_timestamp_format_to_string(option.timestamp));
            break;
        case ITEM_INPUT_MODE:
            option.input_mode = wrap(option.input_mode, forward, INPUT_MODE_NORMAL, INPUT_MODE_END - 1);
            tui_message(TUI_MESSAGE_INFO, "Switched input mode to %s", option_input_mode_to_string(option.input_mode));
            break;
        case ITEM_OUTPUT_MODE:
            option.output_mode = wrap(option.output_mode, forward, OUTPUT_MODE_NORMAL, OUTPUT_MODE_END - 1);
            tty_output_mode_set(option.output_mode);
            tui_message(TUI_MESSAGE_INFO, "Switched output mode to %s", option_output_mode_to_string(option.output_mode));
            break;
        case ITEM_LOG:
            toggle_log();
            break;
        case ITEM_DTR:
            toggle_line(TIOCM_DTR);
            break;
        case ITEM_RTS:
            toggle_line(TIOCM_RTS);
            break;
        case ITEM_MAPPING:
            *item->flag = !*item->flag;
            if (item->reconfigure)
            {
                tty_reconfigure();
            }
            tui_message(TUI_MESSAGE_INFO, "%s is %s", item->label, *item->flag ? "set" : "unset");
            break;
        case ITEM_COMMAND:
            if (step == 0)
            {
                ui.command = item->key;
                tui_close();
            }
            break;
        case ITEM_SEND_PREFIX:
        case ITEM_SEND_NUL:
            if (step == 0)
            {
                ui.command = item->kind == ITEM_SEND_NUL ? TUI_SEND_NUL : TUI_SEND_PREFIX;
                tui_close();
            }
            break;
        default:
            break;
    }
}

static void finish_edit(void)
{
    int rate = atoi(ui.edit);

    ui.editing = false;
    if (ui.edit[0] == 0)
    {
        return;
    }
    if (rate <= 0 || !tty_baudrate_valid(rate))
    {
        tui_message(TUI_MESSAGE_WARNING, "%s is no baud rate this system supports", ui.edit);
        return;
    }
    option.baudrate = rate;
    apply_port();
}

/*************************************************************************/
/* Keys                                                                  */
/*************************************************************************/

typedef enum
{
    KEY_NONE,
    KEY_CHAR,
    KEY_UP,
    KEY_DOWN,
    KEY_LEFT,
    KEY_RIGHT,
    KEY_HOME,
    KEY_END,
    KEY_PAGE_UP,
    KEY_PAGE_DOWN,
    KEY_ENTER,
    KEY_ESCAPE,
    KEY_TAB,
    KEY_BACKTAB,
    KEY_BACKSPACE,
    KEY_CLEAR,
    KEY_PREFIX,
    KEY_MENU,
} tui_key_t;

/* Reads one key from the input. Returns the bytes it took, at least 1. */
static size_t next_key(const char *buffer, size_t count, tui_key_t *key, char *c)
{
    unsigned char first = buffer[0];

    *c = 0;

    if (option.prefix_enabled && first == (unsigned char) option.prefix_code)
    {
        *key = KEY_PREFIX;
        return 1;
    }

    if (first == 0x1b)
    {
        size_t i = 2;
        char final;
        int parameter = 0;

        if (count < 3 || (buffer[1] != '[' && buffer[1] != 'O'))
        {
            *key = KEY_ESCAPE;
            return 1;
        }

        /* Parameters, then the final byte. Modifiers are ignored. */
        while (i < count && ((buffer[i] >= '0' && buffer[i] <= '9') || buffer[i] == ';'))
        {
            if (buffer[i] == ';')
            {
                parameter = parameter ? parameter : -1;
            }
            else if (parameter >= 0)
            {
                parameter = parameter * 10 + buffer[i] - '0';
            }
            i++;
        }
        if (i >= count)
        {
            *key = KEY_NONE;
            return count;
        }
        final = buffer[i];

        switch (final)
        {
            case 'A': *key = KEY_UP; break;
            case 'B': *key = KEY_DOWN; break;
            case 'C': *key = KEY_RIGHT; break;
            case 'D': *key = KEY_LEFT; break;
            case 'H': *key = KEY_HOME; break;
            case 'F': *key = KEY_END; break;
            case 'Z': *key = KEY_BACKTAB; break;
            case '~':
                switch (parameter)
                {
                    case 1: case 7: *key = KEY_HOME; break;
                    case 4: case 8: *key = KEY_END; break;
                    case 5: *key = KEY_PAGE_UP; break;
                    case 6: *key = KEY_PAGE_DOWN; break;
                    default: *key = KEY_NONE; break;
                }
                break;
            default:
                *key = KEY_NONE;
                break;
        }
        return i + 1;
    }

    switch (first)
    {
        case '\r':
        case '\n':
            *key = KEY_ENTER;
            break;
        case '\t':
            *key = KEY_TAB;
            break;
        case 0x7f:
        case 0x08:
            *key = KEY_BACKSPACE;
            break;
        case 0x15: /* ctrl-u */
            *key = KEY_CLEAR;
            break;
        case 0x00: /* ctrl-space */
            *key = KEY_MENU;
            break;
        default:
            if (first >= 0x20 && first < 0x7f)
            {
                *key = KEY_CHAR;
                *c = first;
            }
            else
            {
                *key = KEY_NONE;
            }
            break;
    }
    return 1;
}

static void edit_key(tui_key_t key, char c)
{
    size_t length = strlen(ui.edit);

    switch (key)
    {
        case KEY_CHAR:
            if (c >= '0' && c <= '9' && length < 9)
            {
                ui.edit[length] = c;
                ui.edit[length + 1] = 0;
            }
            break;
        case KEY_BACKSPACE:
            if (length > 0)
            {
                ui.edit[length - 1] = 0;
            }
            break;
        case KEY_CLEAR:
            ui.edit[0] = 0;
            break;
        case KEY_ENTER:
            finish_edit();
            break;
        case KEY_ESCAPE:
            ui.editing = false;
            break;
        default:
            break;
    }
}

static bool is_command_key(char c)
{
    for (size_t i = 0; i < G_N_ELEMENTS(key_items); i++)
    {
        if (key_items[i].kind == ITEM_COMMAND && key_items[i].key == c)
        {
            return true;
        }
    }
    return false;
}

static void switch_tab(int step)
{
    ui.tab = wrap(ui.tab, step, 0, TUI_TAB_END - 1);
    settle();
}

static void handle_key(tui_key_t key, char c)
{
    const item_t *item = current_item();

    if (key == KEY_NONE)
    {
        return;
    }

    ui.message[0] = 0;

    if (ui.editing)
    {
        edit_key(key, c);
        return;
    }

    switch (key)
    {
        case KEY_UP:
            move(-1);
            break;
        case KEY_DOWN:
            move(1);
            break;
        case KEY_PAGE_UP:
            move(-5);
            break;
        case KEY_PAGE_DOWN:
            move(5);
            break;
        case KEY_HOME:
            ui.selected[ui.tab] = 0;
            settle();
            break;
        case KEY_END:
            ui.selected[ui.tab] = tabs[ui.tab].count - 1;
            if (!selectable(current_item()))
            {
                move(-1);
            }
            break;
        case KEY_LEFT:
        case KEY_RIGHT:
            if (cycles(item))
            {
                change(item, key == KEY_LEFT ? -1 : 1);
            }
            else if (item->kind == ITEM_MAPPING || item->kind == ITEM_ECHO || item->kind == ITEM_LOG)
            {
                change(item, 1);
            }
            else
            {
                switch_tab(key == KEY_LEFT ? -1 : 1);
            }
            break;
        case KEY_ENTER:
            change(item, 0);
            break;
        case KEY_TAB:
            switch_tab(1);
            break;
        case KEY_BACKTAB:
            switch_tab(-1);
            break;
        case KEY_ESCAPE:
            tui_close();
            break;
        case KEY_MENU:
            /* After the prefix key ctrl-space sends a NUL; otherwise it
             * closes the menu it opened. */
            ui.command = ui.from_prefix ? TUI_SEND_NUL : 0;
            tui_close();
            break;
        case KEY_PREFIX:
            /* After the prefix key it sends itself; otherwise it closes, and
             * the next key is a key command as usual. */
            ui.command = ui.from_prefix ? TUI_SEND_PREFIX : option.prefix_code;
            tui_close();
            break;
        case KEY_CHAR:
            if (ui.from_prefix && c == ' ')
            {
                /* ctrl-t space: on to the settings */
                ui.from_prefix = false;
                ui.tab = TUI_TAB_SETTINGS;
                settle();
            }
            else if (ui.from_prefix && c == 'q')
            {
                /* ctrl-t q */
                ui.command = 'q';
                tui_close();
            }
            else if (c == ' ')
            {
                change(item, 0);
            }
            else if (c == 'q')
            {
                tui_close();
            }
            else if (c == '?')
            {
                ui.tab = TUI_TAB_KEYS;
                settle();
            }
            else if (c >= '1' && c <= '0' + TUI_TAB_END)
            {
                ui.tab = c - '1';
                settle();
            }
            else if (is_command_key(c))
            {
                /* As if typed after the prefix key. */
                ui.command = c;
                tui_close();
            }
            break;
        default:
            break;
    }
}

/*************************************************************************/
/* Rendering                                                             */
/*************************************************************************/

/* One line inside the box, being built. */
typedef struct
{
    GString *text;
    int room;
    const char *background;
} line_t;

static void paint(GString *s, const char *background, const char *style)
{
    /* Two sequences, because some terminals only take 16 parameters each. */
    g_string_append_printf(s, "\x1b[0;%sm\x1b[%sm", background, style);
}

/* Columns of UTF-8 text; everything used here is one column wide. */
static int width(const char *text)
{
    int columns = 0;

    for (; *text; text++)
    {
        columns += ((unsigned char) *text & 0xc0) != 0x80;
    }
    return columns;
}

static line_t line_begin(int inner, const char *background)
{
    line_t line = { g_string_new(NULL), inner, background };

    paint(line.text, THEME_BACKGROUND, THEME_PURPLE);
    g_string_append(line.text, "\xe2\x94\x82");
    return line;
}

static void put(line_t *line, const char *style, const char *text)
{
    paint(line->text, line->background, style);
    for (; *text && line->room > 0; text++)
    {
        g_string_append_c(line->text, *text);
        /* Continuation bytes follow their character. */
        while ((text[1] & 0xc0) == 0x80)
        {
            g_string_append_c(line->text, *++text);
        }
        line->room--;
    }
}

static void putf(line_t *line, const char *style, const char *format, ...)
    __attribute__((format(printf, 3, 4)));

static void putf(line_t *line, const char *style, const char *format, ...)
{
    va_list args;
    char *text;

    va_start(args, format);
    text = g_strdup_vprintf(format, args);
    va_end(args);
    put(line, style, text);
    g_free(text);
}

/* Text padded or cut to exactly `columns`. */
static void put_column(line_t *line, const char *style, const char *text, int columns)
{
    int room = line->room;
    int pad;

    put(line, style, text);
    pad = columns - (room - line->room);
    while (pad-- > 0 && line->room > 0)
    {
        g_string_append_c(line->text, ' ');
        line->room--;
    }
}

static void line_end(GPtrArray *lines, line_t *line)
{
    paint(line->text, line->background, THEME_TEXT);
    for (; line->room > 0; line->room--)
    {
        g_string_append_c(line->text, ' ');
    }
    paint(line->text, THEME_BACKGROUND, THEME_PURPLE);
    g_string_append(line->text, "\xe2\x94\x82\x1b[0m");
    g_ptr_array_add(lines, g_string_free(line->text, false));
}

static void border(GPtrArray *lines, const char *left, const char *title,
                   const char *note, const char *note_style, const char *right, int inner)
{
    GString *s = g_string_new(NULL);
    int rest = inner - width(title) - (note ? width(note) + 1 : 0);

    paint(s, THEME_BACKGROUND, THEME_PURPLE);
    g_string_append(s, left);
    paint(s, THEME_BACKGROUND, THEME_PINK);
    g_string_append(s, title);
    paint(s, THEME_BACKGROUND, THEME_PURPLE);
    for (; rest > 0; rest--)
    {
        g_string_append(s, "\xe2\x94\x80");
    }
    if (note)
    {
        paint(s, THEME_BACKGROUND, note_style);
        g_string_append(s, note);
        paint(s, THEME_BACKGROUND, THEME_PURPLE);
        g_string_append(s, "\xe2\x94\x80");
    }
    g_string_append(s, right);
    g_string_append(s, "\x1b[0m");
    g_ptr_array_add(lines, g_string_free(s, false));
}

static void blank(GPtrArray *lines, int inner)
{
    line_t line = line_begin(inner, THEME_BACKGROUND);
    line_end(lines, &line);
}

static void render_tabs(GPtrArray *lines, int inner)
{
    line_t line = line_begin(inner, THEME_BACKGROUND);

    for (int i = 0; i < TUI_TAB_END; i++)
    {
        put(&line, THEME_TEXT, " ");
        putf(&line, i == (int) ui.tab ? THEME_BUTTON : THEME_TEXT, " %s ", tabs[i].name);
    }
    line_end(lines, &line);
}

static void render_status(GPtrArray *lines, int inner)
{
    line_t line = line_begin(inner, THEME_BACKGROUND);
    char rx[32], tx[32];
    unsigned long rx_total, tx_total;

    tty_statistics(&rx_total, &tx_total);
    human_bytes(rx, sizeof(rx), rx_total);
    human_bytes(tx, sizeof(tx), tx_total);

    if (tty_device_fd() >= 0)
    {
        put(&line, THEME_GREEN, " \xe2\x97\x8f connected");
    }
    else
    {
        put(&line, THEME_ORANGE, " \xe2\x97\x8f waiting");
    }
    putf(&line, THEME_COMMENT, "  %d %d%c%d  ", option.baudrate, option.databits,
         parity_letter(option.parity), option.stopbits);
    put(&line, THEME_CYAN, "rx ");
    putf(&line, THEME_TEXT, "%s  ", rx);
    put(&line, THEME_CYAN, "tx ");
    putf(&line, THEME_TEXT, "%s", tx);
    line_end(lines, &line);
}

static void render_inputs(line_t *line)
{
    static const struct { const char *name; int mask; } inputs[] =
    {
        { "CTS", TIOCM_CTS }, { "DSR", TIOCM_DSR }, { "CD", TIOCM_CD }, { "RI", TIOCM_RI },
    };
    int state;
    bool known = line_state(&state) >= 0;

    for (size_t i = 0; i < G_N_ELEMENTS(inputs); i++)
    {
        putf(line, THEME_COMMENT, "%s ", inputs[i].name);
        if (known)
        {
            putf(line, THEME_TEXT, "%-6s", (state & inputs[i].mask) ? "low" : "high");
        }
        else
        {
            put(line, THEME_TEXT, "\xe2\x80\x93     ");
        }
    }
}

static void render_item(GPtrArray *lines, int inner, int index)
{
    const item_t *item = &tabs[ui.tab].items[index];
    bool chosen = index == ui.selected[ui.tab];
    line_t line = line_begin(inner, chosen ? THEME_HIGHLIGHT : THEME_BACKGROUND);
    /* Comment grey would hardly be readable on the highlighted row. */
    const char *quiet = chosen ? THEME_TEXT : THEME_COMMENT;
    bool on, boolean;
    const char *value;

    if (item->kind == ITEM_HEADING && item->label == NULL)
    {
        if (ui.from_prefix)
        {
            put(&line, THEME_CYAN, " NEXT KEY");
            putf(&line, THEME_COMMENT, "   ctrl-%c pressed, which command?", option.prefix_key);
        }
        else
        {
            putf(&line, THEME_CYAN, " AFTER CTRL-%c", g_ascii_toupper(option.prefix_key));
        }
        line_end(lines, &line);
        return;
    }

    if (item->kind == ITEM_HEADING)
    {
        putf(&line, THEME_CYAN, " %s", item->label);
        line_end(lines, &line);
        return;
    }

    put(&line, THEME_PINK, chosen ? " \xe2\x96\xb8 " : "   ");

    switch (item->kind)
    {
        case ITEM_COMMAND:
        case ITEM_SEND_PREFIX:
        case ITEM_SEND_NUL:
        {
            /* The key after the prefix; the heading names the prefix. */
            char key[24];

            if (item->kind == ITEM_SEND_NUL)
            {
                snprintf(key, sizeof(key), "ctrl-space");
            }
            else if (item->kind == ITEM_SEND_PREFIX)
            {
                snprintf(key, sizeof(key), "ctrl-%c", option.prefix_key);
            }
            else if (item->key == ' ')
            {
                snprintf(key, sizeof(key), "space");
            }
            else
            {
                snprintf(key, sizeof(key), "%c", item->key);
            }
            put_column(&line, THEME_CYAN, key, 12);
        }
            put(&line, chosen ? THEME_STRONG : THEME_TEXT, item->label);
            break;

        case ITEM_LINE_INPUTS:
            put_column(&line, THEME_TEXT, item->label, 16);
            put(&line, THEME_TEXT, "  ");
            render_inputs(&line);
            break;

        case ITEM_MAPPING:
            put_column(&line, chosen ? THEME_STRONG : THEME_TEXT, item->label, 10);
            value = item_value(item, &on, &boolean);
            put_column(&line, on ? THEME_GREEN : quiet, value, 5);
            put(&line, quiet, item->help);
            break;

        default:
            put_column(&line, chosen ? THEME_STRONG : THEME_TEXT, item->label, 16);
            if (chosen && ui.editing)
            {
                put(&line, THEME_YELLOW, ui.edit);
                put(&line, THEME_BUTTON, " ");
                putf(&line, THEME_COMMENT, "   now %d", option.baudrate);
                break;
            }
            value = item_value(item, &on, &boolean);
            if (chosen && cycles(item))
            {
                put(&line, THEME_PINK, "\xe2\x97\x82 ");
                put(&line, THEME_YELLOW, value);
                put(&line, THEME_PINK, " \xe2\x96\xb8");
            }
            else
            {
                put(&line, THEME_TEXT, "  ");
                put(&line, boolean ? (on ? THEME_GREEN : quiet) : THEME_YELLOW, value);
            }
            break;
    }
    line_end(lines, &line);
}

/* A line about the selected item. */
static void render_about(GPtrArray *lines, int inner)
{
    const item_t *item = current_item();
    line_t line = line_begin(inner, THEME_BACKGROUND);
    const char *file;

    if (ui.editing)
    {
        put(&line, THEME_COMMENT, " Type a baud rate, for example 74880");
    }
    else if (item->kind == ITEM_LOG)
    {
        file = log_get_filename();
        if (option.log && file)
        {
            putf(&line, THEME_COMMENT, " Writing to %s", file);
        }
        else if (option.log_filename)
        {
            putf(&line, THEME_COMMENT, " Writes to %s", option.log_filename);
        }
        else
        {
            put(&line, THEME_COMMENT, " Writes into a new file in the current directory");
        }
    }
    else if (ui.from_prefix && ui.tab == TUI_TAB_KEYS)
    {
        put(&line, THEME_COMMENT, " The command of the key runs, the menu closes");
    }
    else if (item->kind == ITEM_COMMAND || item->kind == ITEM_SEND_PREFIX || item->kind == ITEM_SEND_NUL)
    {
        put(&line, THEME_COMMENT, " The menu closes and the command runs");
    }
    else if (item->help && ui.tab != TUI_TAB_MAPPINGS)
    {
        putf(&line, THEME_COMMENT, " %s", item->help);
    }
    line_end(lines, &line);
}

typedef struct
{
    const char *key;
    const char *effect;
} hint_t;

/* Key and effect pairs, flowed into as many lines as they need; after the
 * pair `break_after` a new line starts in any case. */
static void flow_hints(GPtrArray *lines, int inner, const hint_t *hints, int count, int break_after)
{
    line_t line = line_begin(inner, THEME_BACKGROUND);

    for (int i = 0; i < count; i++)
    {
        int needed = 1 + width(hints[i].key) + 1 + width(hints[i].effect) + 2;

        if (needed > line.room && line.room < inner)
        {
            line_end(lines, &line);
            line = line_begin(inner, THEME_BACKGROUND);
        }
        putf(&line, THEME_CYAN, " %s", hints[i].key);
        putf(&line, THEME_COMMENT, " %s  ", hints[i].effect);
        if (i == break_after && i < count - 1)
        {
            line_end(lines, &line);
            line = line_begin(inner, THEME_BACKGROUND);
        }
    }
    if (line.room < inner)
    {
        line_end(lines, &line);
    }
    else
    {
        g_string_free(line.text, true);
    }
}

static void render_hints(GPtrArray *lines, int inner)
{
    hint_t hints[12];
    int count = 0;

#define HINT(k, e) hints[count++] = (hint_t) { k, e }
    int break_after = -1;
    if (ui.editing)
    {
        HINT("Enter", "set");
        HINT("Backspace", "delete");
        HINT("Ctrl+U", "clear");
        HINT("Esc", "cancel");
    }
    else if (ui.from_prefix)
    {
        HINT("b c e f \xe2\x80\xa6", "run it");
        HINT("Space", "settings");
        HINT("Esc", "cancel");
        break_after = count - 1;
        HINT("\xe2\x86\x91\xe2\x86\x93 Enter", "choose");
        HINT("Tab", "next tab");
    }
    else
    {
        switch (ui.tab)
        {
            case TUI_TAB_SETTINGS:
                HINT("\xe2\x86\x91\xe2\x86\x93", "option");
                HINT("\xe2\x86\x90\xe2\x86\x92", "change");
                HINT("Enter", "edit");
                break;
            case TUI_TAB_MAPPINGS:
                HINT("\xe2\x86\x91\xe2\x86\x93", "mapping");
                HINT("Enter", "toggle");
                break;
            default:
                HINT("\xe2\x86\x91\xe2\x86\x93", "command");
                HINT("Enter", "run");
                break;
        }
        HINT("Tab", "next tab");
        HINT("Esc/q/Ctrl+Space", "close");
        break_after = count - 1;
        HINT("1-3", "tab");
        HINT("?", "keys");
        HINT("b c e f \xe2\x80\xa6", "key commands, as after the prefix");
    }
#undef HINT

    flow_hints(lines, inner, hints, count, break_after);
}

static int hint_lines(int inner);

/* The most lines render_hints() takes in any tab or state. */
static int max_hint_lines(int inner)
{
    tui_tab_t tab = ui.tab;
    bool from_prefix = ui.from_prefix, editing = ui.editing;
    int most = 0;

    ui.from_prefix = false;
    ui.editing = false;
    for (int i = 0; i < TUI_TAB_END; i++)
    {
        ui.tab = i;
        most = MAX(most, hint_lines(inner));
    }
    ui.from_prefix = true;
    most = MAX(most, hint_lines(inner));
    ui.from_prefix = false;
    ui.editing = true;
    most = MAX(most, hint_lines(inner));

    ui.tab = tab;
    ui.from_prefix = from_prefix;
    ui.editing = editing;
    return most;
}

/* How many lines render_hints() takes, to know the room for the list. */
static int hint_lines(int inner)
{
    GPtrArray *lines = g_ptr_array_new_with_free_func(g_free);
    int count;

    render_hints(lines, inner);
    count = lines->len;
    g_ptr_array_free(lines, true);
    return count;
}

static void terminal_size(int *rows, int *cols)
{
    struct winsize size;

    if (ioctl(screen_terminal_fd(), TIOCGWINSZ, &size) == 0 && size.ws_row > 0 && size.ws_col > 0)
    {
        *rows = size.ws_row;
        *cols = size.ws_col;
    }
    else
    {
        *rows = 24;
        *cols = 80;
    }
}

/* Draws the lines as a box in the middle of the screen, and frees them. */
static void show(GPtrArray *lines, int inner)
{
    GString *screen = g_string_new(NULL);
    int top = MAX(ui.rows - (int) lines->len, 0) / 2 + 1;
    int left = MAX(ui.cols - (inner + 2), 0) / 2 + 1;

    /* Over the session, as it goes on; otherwise on an empty screen. */
    bool over_session = screen_active() && tui_active;

    if (!over_session)
    {
        /* Synchronized update, so the terminal shows no half drawn box. */
        g_string_append(screen, "\x1b[?2026h\x1b[0m\x1b[2J");
    }
    for (guint i = 0; i < lines->len && (int) i < ui.rows; i++)
    {
        g_string_append_printf(screen, "\x1b[%d;%dH%s", top + i, left, (char *) lines->pdata[i]);
    }

    if (over_session)
    {
        screen_overlay_draw(screen->str, screen->len);
    }
    else
    {
        g_string_append(screen, "\x1b[?2026l");
        fwrite(screen->str, 1, screen->len, stdout);
        fflush(stdout);
    }

    g_string_free(screen, true);
    g_ptr_array_free(lines, true);
}

static void render(void)
{
    GPtrArray *lines = g_ptr_array_new_with_free_func(g_free);
    const tab_t *tab = &tabs[ui.tab];
    int inner, room, first, footer;
    char note[PATH_MAX + 8];
    int state;

    terminal_size(&ui.rows, &ui.cols);
    inner = CLAMP(ui.cols - 4, 1, 66);

    /* Remembered to notice changes in tui_tick(). */
    tty_statistics(&ui.rx, &ui.tx);
    ui.lines = line_state(&state) < 0 ? -1 : state;
    ui.connected = tty_device_fd() >= 0;
    ui.dirty = false;
    ui.drawn = g_get_monotonic_time();

    snprintf(note, sizeof(note), " %s ", device_name ? device_name : "no device");
    if (width(note) > inner - 8)
    {
        note[0] = 0;
    }
    border(lines, "\xe2\x95\xad", " TIO ", note[0] ? note : NULL,
           ui.connected ? THEME_GREEN : THEME_ORANGE, "\xe2\x95\xae", inner);
    render_tabs(lines, inner);
    render_status(lines, inner);
    blank(lines, inner);

    /* The same size for every tab and state, so nothing jumps: the
     * longest list, a line for messages and the most hint lines. Below the
     * list: about, message, separator, hints, border. */
    int hints = max_hint_lines(inner);
    int longest = 0;
    for (int i = 0; i < TUI_TAB_END; i++)
    {
        longest = MAX(longest, tabs[i].count);
    }
    footer = 4 + 1 + 1 + 1 + hints + 1;
    room = CLAMP(ui.rows - footer, 1, longest);
    first = MAX(ui.selected[ui.tab] + 1 - room, 0);
    /* Keep the heading above the selection in view if possible. */
    if (first > 0 && tab->items[first - 1].kind == ITEM_HEADING && ui.selected[ui.tab] - first + 2 <= room)
    {
        first--;
    }
    for (int i = first; i < first + room; i++)
    {
        if (i < tab->count)
        {
            render_item(lines, inner, i);
        }
        else
        {
            blank(lines, inner);
        }
    }

    render_about(lines, inner);
    {
        line_t line = line_begin(inner, THEME_BACKGROUND);
        if (ui.message[0] == 0)
        {
            /* Kept free, so a message does not move the box. */
        }
        else if (ui.level == TUI_MESSAGE_WARNING)
        {
            putf(&line, THEME_ORANGE, " ! %s", ui.message);
        }
        else
        {
            putf(&line, THEME_GREEN, " \xe2\x80\xba %s", ui.message);
        }
        line_end(lines, &line);
    }
    border(lines, "\xe2\x94\x9c", "", NULL, NULL, "\xe2\x94\xa4", inner);
    guint before = lines->len;
    render_hints(lines, inner);
    while ((int) (lines->len - before) < hints)
    {
        blank(lines, inner);
    }
    border(lines, "\xe2\x95\xb0", "", NULL, NULL, "\xe2\x95\xaf", inner);

    show(lines, inner);
}

/*************************************************************************/
/* Interface                                                             */
/*************************************************************************/

static void restore(void)
{
    if (tui_active)
    {
        tui_active = false;
        if (screen_active())
        {
            screen_overlay_end();
        }
        else
        {
            fputs("\x1b[0m\x1b[?7h\x1b[?25h\x1b[?1049l", stdout);
            fflush(stdout);
        }
    }
}

bool tui_available(void)
{
    return isatty(STDOUT_FILENO);
}

void tui_open(tui_tab_t tab)
{
    if (!ui.restore_registered)
    {
        /* Back to the normal screen even when quitting from the menu. */
        atexit(restore);
        ui.restore_registered = true;
    }

    ui.tab = tab;
    ui.editing = false;
    ui.from_prefix = false;
    ui.message[0] = 0;
    ui.command = 0;
    settle();

    /* Alternate screen, no cursor, no line wrap: what was on the screen
     * comes back on closing. */
    if (screen_active())
    {
        screen_overlay_begin();
    }
    else
    {
        fputs("\x1b[?1049h\x1b[?25l\x1b[?7l", stdout);
    }
    tui_active = true;
    render();
}

void tui_open_prefix(void)
{
    /* The list starts on its first command each time. */
    ui.selected[TUI_TAB_KEYS] = 0;
    tui_open(TUI_TAB_KEYS);
    ui.from_prefix = true;
    render();
}

void tui_close(void)
{
    restore();
}

size_t tui_input(const char *buffer, size_t count)
{
    size_t used = 0;

    while (used < count && tui_active)
    {
        tui_key_t key;
        char c;

        used += next_key(buffer + used, count - used, &key, &c);
        handle_key(key, c);
    }

    if (tui_active)
    {
        render();
    }
    return used;
}

void tui_tick(void)
{
    int rows, cols, state, lines;
    unsigned long rx, tx;

    if (!tui_active)
    {
        return;
    }

    terminal_size(&rows, &cols);
    tty_statistics(&rx, &tx);
    lines = line_state(&state) < 0 ? -1 : state;

    /* Counters change with every byte; they are redrawn a few times a second. */
    if (ui.dirty || rows != ui.rows || cols != ui.cols || ui.connected != (tty_device_fd() >= 0) ||
        (screen_changed() && g_get_monotonic_time() - ui.drawn > 50000) ||
        ((rx != ui.rx || tx != ui.tx || lines != ui.lines) && g_get_monotonic_time() - ui.drawn > 250000))
    {
        render();
    }
}

char tui_take_command(void)
{
    char command = ui.command;

    ui.command = 0;
    return command;
}

void tui_message(tui_message_t level, const char *format, ...)
{
    va_list args;

    va_start(args, format);
    vsnprintf(ui.message, sizeof(ui.message), format, args);
    va_end(args);

    ui.level = level;
    ui.dirty = true;
}

/*************************************************************************/
/* Choosing a device                                                     */
/*************************************************************************/

typedef struct
{
    char *path;
    char *name;
    char *description;
    char *details;
    char *driver;
} pick_entry_t;

static struct
{
    GPtrArray *entries;
    int selected;
    /* The port setting in focus, or -1: the list of devices. */
    int setting;
    double next_refresh;
} pick;

/* The port settings offered before connecting: those of the Settings tab. */
#define PICK_SETTINGS 5
static const item_t *const pick_settings = &settings_items[1];

/* Changes a port setting before connecting; there is no port to apply it
 * to yet. */
static void pick_change(const item_t *item, int step)
{
    switch (item->kind)
    {
        case ITEM_BAUDRATE:
            step_baudrate_quietly(step);
            break;
        case ITEM_DATABITS:
            option.databits = wrap(option.databits, step, 5, 8);
            break;
        case ITEM_PARITY:
            option.parity = wrap(option.parity, step, PARITY_NONE, PARITY_SPACE);
            break;
        case ITEM_STOPBITS:
            option.stopbits = wrap(option.stopbits, step, 1, 2);
            break;
        case ITEM_FLOW:
            option.flow = wrap(option.flow, step, FLOW_NONE, FLOW_SOFT);
            break;
        default:
            break;
    }
}

static void pick_entry_free(gpointer data)
{
    pick_entry_t *entry = data;

    g_free(entry->path);
    g_free(entry->name);
    g_free(entry->description);
    g_free(entry->details);
    g_free(entry->driver);
    g_free(entry);
}

/* What the USB device behind a tty says about itself. */
static bool usb_info(const char *name, char *manufacturer, char *product,
                     char *ids, char *serial, size_t size)
{
#ifndef __linux__
    /* Only Linux has sysfs; elsewhere the search fills in device->info. */
    (void) name; (void) manufacturer; (void) product; (void) ids; (void) serial; (void) size;
    return false;
#else
    char link[PATH_MAX];
    char vendor[16] = "", model[16] = "";
    char *dir;

    snprintf(link, sizeof(link), "/sys/class/tty/%s/device", name);
    dir = realpath(link, NULL);
    if (dir == NULL)
    {
        return false;
    }

    /* Up from the interface to the device, which knows its IDs. */
    for (int depth = 0; depth < 6 && strlen(dir) > strlen("/sys/devices"); depth++)
    {
        if (fs_read_file_stripped(vendor, sizeof(vendor), "%s/idVendor", dir) > 0)
        {
            fs_read_file_stripped(model, sizeof(model), "%s/idProduct", dir);
            if (fs_read_file_stripped(manufacturer, size, "%s/manufacturer", dir) <= 0)
            {
                manufacturer[0] = 0;
            }
            if (fs_read_file_stripped(product, size, "%s/product", dir) <= 0)
            {
                product[0] = 0;
            }
            if (fs_read_file_stripped(serial, size, "%s/serial", dir) <= 0)
            {
                serial[0] = 0;
            }
            snprintf(ids, size, "%s:%s", vendor, model);
            free(dir);
            return true;
        }
        *strrchr(dir, '/') = 0;
    }
    free(dir);
    return false;
#endif
}

static char *age(double seconds)
{
    if (seconds < 60)
    {
        return g_strdup_printf("%d s", (int) seconds);
    }
    if (seconds < 3600)
    {
        return g_strdup_printf("%d min", (int) (seconds / 60));
    }
    if (seconds < 86400)
    {
        return g_strdup_printf("%d h", (int) (seconds / 3600));
    }
    return g_strdup_printf("%d days", (int) (seconds / 86400));
}

static pick_entry_t *pick_entry_new(const device_t *device)
{
    pick_entry_t *entry = g_new0(pick_entry_t, 1);
    char manufacturer[128], product[128], ids[32], serial[128];
    const char *slash = strrchr(device->path, '/');
    GString *details = g_string_new(device->info ? device->info : device->path);
    char *since = age(device->uptime);

    entry->path = g_strdup(device->path);
    if (device->name)
    {
        entry->name = g_strdup(device->name);
    }
    else
    {
        entry->name = g_strdup(slash ? slash + 1 : device->path);
    }
    entry->driver = g_strdup(device->driver);

    if (usb_info(entry->name, manufacturer, product, ids, serial, sizeof(manufacturer)))
    {
        if (product[0] == 0)
        {
            g_strlcpy(product, device->description, sizeof(product));
        }
        /* "FTDI FT232R USB UART", but not "Arduino LLC Arduino LLC Uno" */
        if (manufacturer[0] && strncasecmp(product, manufacturer, strlen(manufacturer)) != 0)
        {
            entry->description = g_strdup_printf("%s %s", manufacturer, product);
        }
        else
        {
            entry->description = g_strdup(product[0] ? product : "USB serial device");
        }
        g_string_append_printf(details, " \xc2\xb7 USB %s", ids);
        if (serial[0])
        {
            g_string_append_printf(details, " \xc2\xb7 S/N %s", serial);
        }
    }
    else
    {
        entry->description = g_strdup(device->description[0] ? device->description : "serial port");
    }

    if (device->tid[0])
    {
        g_string_append_printf(details, " \xc2\xb7 TID %s", device->tid);
    }
    if (device->uptime > 0)
    {
        g_string_append_printf(details, " \xc2\xb7 since %s", since);
    }
    g_free(since);
    entry->details = g_string_free(details, false);
    return entry;
}

/* Searches again, keeping the same device selected. */
static void pick_refresh(void)
{
    GPtrArray *entries = g_ptr_array_new_with_free_func(pick_entry_free);
    char *chosen = NULL;
    GList *list;

    if (pick.entries && pick.selected < (int) pick.entries->len)
    {
        chosen = g_strdup(((pick_entry_t *) pick.entries->pdata[pick.selected])->path);
    }
    else if (pick.entries)
    {
        /* The demo board stays selected. */
        pick.selected = -1;
    }

    /* Newest first: the device just plugged in is on top. */
    list = tty_search_for_serial_devices();
    for (GList *iter = g_list_last(list); iter != NULL; iter = g_list_previous(iter))
    {
        g_ptr_array_add(entries, pick_entry_new(iter->data));
    }

    if (pick.entries)
    {
        g_ptr_array_free(pick.entries, true);
    }
    pick.entries = entries;

    if (pick.selected == -1)
    {
        pick.selected = entries->len;
    }
    else
    {
        pick.selected = 0;
        for (guint i = 0; chosen && i < entries->len; i++)
        {
            if (strcmp(((pick_entry_t *) entries->pdata[i])->path, chosen) == 0)
            {
                pick.selected = i;
            }
        }
    }
    g_free(chosen);
}

static void render_picker(void)
{
    GPtrArray *lines = g_ptr_array_new_with_free_func(g_free);
    int count = pick.entries->len;
    int inner, name_width = 6, driver_width = 6, room, first, footer;
    line_t line;
    static const hint_t edit_hints[] =
    {
        { "Enter", "set" },
        { "Backspace", "delete" },
        { "Ctrl+U", "clear" },
        { "Esc", "cancel" },
    };
    static const hint_t hints[] =
    {
        { "\xe2\x86\x91\xe2\x86\x93", "choose" },
        { "\xe2\x86\x90\xe2\x86\x92", "change" },
        { "Enter", "connect, edit" },
        { "Esc/q", "quit" },
        { "1-9", "connect directly" },
        { "d", "demo board" },
    };

    terminal_size(&ui.rows, &ui.cols);
    inner = CLAMP(ui.cols - 4, 1, 76);

    for (int i = 0; i < count; i++)
    {
        pick_entry_t *entry = pick.entries->pdata[i];
        name_width = MAX(name_width, width(entry->name));
        driver_width = MAX(driver_width, width(entry->driver));
    }
    name_width = MIN(name_width, 16);
    driver_width = MIN(driver_width, 12);

    border(lines, "\xe2\x95\xad", " TIO ", " choose a device ", THEME_CYAN, "\xe2\x95\xae", inner);

    line = line_begin(inner, THEME_BACKGROUND);
    put(&line, THEME_CYAN, " PORT");
    putf(&line, THEME_COMMENT, "   %d %d%c%d", option.baudrate, option.databits,
         parity_letter(option.parity), option.stopbits);
    line_end(lines, &line);
    for (int i = 0; i < PICK_SETTINGS; i++)
    {
        const item_t *item = &pick_settings[i];
        bool chosen = i == pick.setting;
        bool on, boolean;
        const char *value = item_value(item, &on, &boolean);

        line = line_begin(inner, chosen ? THEME_HIGHLIGHT : THEME_BACKGROUND);
        put(&line, THEME_PINK, chosen ? " \xe2\x96\xb8 " : "   ");
        put_column(&line, chosen ? THEME_STRONG : THEME_TEXT, item->label, 16);
        if (chosen && ui.editing)
        {
            put(&line, THEME_YELLOW, ui.edit);
            put(&line, THEME_BUTTON, " ");
            putf(&line, THEME_COMMENT, "   now %d", option.baudrate);
        }
        else if (chosen)
        {
            put(&line, THEME_PINK, "\xe2\x97\x82 ");
            put(&line, THEME_YELLOW, value);
            put(&line, THEME_PINK, " \xe2\x96\xb8");
        }
        else
        {
            put(&line, THEME_TEXT, "  ");
            put(&line, THEME_YELLOW, value);
        }
        line_end(lines, &line);
    }
    blank(lines, inner);

    line = line_begin(inner, THEME_BACKGROUND);
    put(&line, THEME_CYAN, "      ");
    put_column(&line, THEME_CYAN, "DEVICE", name_width + 2);
    put_column(&line, THEME_CYAN, "DESCRIPTION", inner - 6 - (name_width + 2) - driver_width - 1);
    put(&line, THEME_CYAN, "DRIVER");
    line_end(lines, &line);

    /* Border, port, blank, header; below: blank, about, message,
     * separator, hints, border. */
    footer = 1 + 1 + PICK_SETTINGS + 1 + 1 + 1 + 1 + 1 + 1 + 2 + 1;
    room = MAX(ui.rows - footer, 1);
    first = pick.setting < 0 ? MAX(pick.selected + 1 - room, 0) : 0;

    if (count == 0)
    {
        line = line_begin(inner, THEME_BACKGROUND);
        put(&line, THEME_COMMENT, "      No serial device found yet, the list follows plugging in");
        line_end(lines, &line);
    }
    for (int i = first; i < count && i < first + room; i++)
    {
        pick_entry_t *entry = pick.entries->pdata[i];
        bool chosen = pick.setting < 0 && i == pick.selected;
        int description_width = inner - 6 - (name_width + 2) - driver_width - 1;

        line = line_begin(inner, chosen ? THEME_HIGHLIGHT : THEME_BACKGROUND);
        put(&line, THEME_PINK, chosen ? " \xe2\x96\xb8" : "  ");
        if (i < 9)
        {
            putf(&line, THEME_PURPLE, "%2d  ", i + 1);
        }
        else
        {
            put(&line, THEME_PURPLE, "    ");
        }
        put_column(&line, THEME_STRONG, entry->name, name_width + 2);
        put_column(&line, THEME_YELLOW, entry->description, description_width);
        put(&line, chosen ? THEME_TEXT : THEME_COMMENT, " ");
        put(&line, chosen ? THEME_TEXT : THEME_COMMENT, entry->driver);
        line_end(lines, &line);
    }

    bool demo_chosen = pick.setting < 0 && pick.selected == count;
    line = line_begin(inner, demo_chosen ? THEME_HIGHLIGHT : THEME_BACKGROUND);
    put(&line, THEME_PINK, demo_chosen ? " \xe2\x96\xb8" : "  ");
    put(&line, THEME_GREEN, "  +  demo board");
    put(&line, demo_chosen ? THEME_TEXT : THEME_COMMENT, "      a simulated device, to try tio");
    line_end(lines, &line);

    blank(lines, inner);
    line = line_begin(inner, THEME_BACKGROUND);
    if (ui.editing)
    {
        put(&line, THEME_COMMENT, " Type a baud rate, for example 74880");
    }
    else if (pick.setting >= 0)
    {
        putf(&line, THEME_COMMENT, " %s", pick_settings[pick.setting].help);
    }
    else if (pick.selected < count)
    {
        putf(&line, THEME_COMMENT, " %s", ((pick_entry_t *) pick.entries->pdata[pick.selected])->details);
    }
    else
    {
        put(&line, THEME_COMMENT, " Boots like a small board and answers on a shell, 115200 8N1");
    }
    line_end(lines, &line);

    line = line_begin(inner, THEME_BACKGROUND);
    if (ui.message[0] && ui.level == TUI_MESSAGE_WARNING)
    {
        putf(&line, THEME_ORANGE, " ! %s", ui.message);
    }
    else if (ui.message[0])
    {
        putf(&line, THEME_GREEN, " \xe2\x80\xba %s", ui.message);
    }
    line_end(lines, &line);

    border(lines, "\xe2\x94\x9c", "", NULL, NULL, "\xe2\x94\xa4", inner);
    guint before = lines->len;
    if (ui.editing)
    {
        flow_hints(lines, inner, edit_hints, G_N_ELEMENTS(edit_hints), -1);
    }
    else
    {
        flow_hints(lines, inner, hints, G_N_ELEMENTS(hints), 3);
    }
    while (lines->len - before < 2)
    {
        blank(lines, inner);
    }
    border(lines, "\xe2\x95\xb0", "", NULL, NULL, "\xe2\x95\xaf", inner);

    show(lines, inner);
}

/* Returns the device to connect to, "" for the demo board, NULL to quit. */
/* Up or down through the port settings, the devices and the demo board. */
static void pick_move(int step)
{
    int count = pick.entries->len;
    int total = PICK_SETTINGS + count + 1;
    int at = pick.setting >= 0 ? pick.setting : PICK_SETTINGS + pick.selected;

    at = (at + step + total) % total;
    if (at < PICK_SETTINGS)
    {
        pick.setting = at;
    }
    else
    {
        pick.setting = -1;
        pick.selected = at - PICK_SETTINGS;
    }
}

static char *pick_key(tui_key_t key, char c, bool *done)
{
    int count = pick.entries->len;

    *done = false;
    ui.message[0] = 0;

    if (ui.editing)
    {
        edit_key(key, c);
        return NULL;
    }

    switch (key)
    {
        case KEY_UP:
            pick_move(-1);
            break;
        case KEY_DOWN:
            pick_move(1);
            break;
        case KEY_HOME:
        case KEY_PAGE_UP:
            pick.setting = 0;
            break;
        case KEY_END:
        case KEY_PAGE_DOWN:
            pick.setting = -1;
            pick.selected = count;
            break;
        case KEY_LEFT:
        case KEY_RIGHT:
            if (pick.setting >= 0)
            {
                pick_change(&pick_settings[pick.setting], key == KEY_LEFT ? -1 : 1);
            }
            else
            {
                step_baudrate_quietly(key == KEY_LEFT ? -1 : 1);
            }
            break;
        case KEY_ENTER:
            if (pick.setting >= 0)
            {
                if (pick_settings[pick.setting].kind == ITEM_BAUDRATE)
                {
                    ui.editing = true;
                    ui.edit[0] = 0;
                }
                else
                {
                    pick_change(&pick_settings[pick.setting], 1);
                }
                break;
            }
            *done = true;
            return pick.selected < count ? g_strdup(((pick_entry_t *) pick.entries->pdata[pick.selected])->path)
                                         : g_strdup("");
        case KEY_ESCAPE:
        case KEY_PREFIX:
            *done = true;
            return NULL;
        case KEY_CHAR:
            if (c == 'q' || c == 'Q')
            {
                *done = true;
                return NULL;
            }
            if (c == 'd' || c == 'D')
            {
                *done = true;
                return g_strdup("");
            }
            if (c >= '1' && c <= '9')
            {
                if (c - '1' < count)
                {
                    *done = true;
                    return g_strdup(((pick_entry_t *) pick.entries->pdata[c - '1'])->path);
                }
                ui.message[0] = 0;
                snprintf(ui.message, sizeof(ui.message), "There is no device %c.", c);
            }
            break;
        case KEY_NONE:
            /* Ctrl+C arrives as a byte of its own, see tui_pick_device(). */
            break;
        default:
            break;
    }
    return NULL;
}

char *tui_pick_device(bool *demo)
{
    struct termios saved, raw;
    char *result = NULL;
    bool done = false;

    *demo = false;

    if (tcgetattr(STDIN_FILENO, &saved) != 0)
    {
        return NULL;
    }
    raw = saved;
    cfmakeraw(&raw);
    tcsetattr(STDIN_FILENO, TCSANOW, &raw);

    if (!ui.restore_registered)
    {
        atexit(restore);
        ui.restore_registered = true;
    }
    fputs("\x1b[?1049h\x1b[?25l\x1b[?7l", stdout);
    tui_active = true;
    ui.message[0] = 0;

    pick.entries = NULL;
    pick.selected = 0;
    pick.setting = -1;
    ui.editing = false;
    pick_refresh();
    pick.next_refresh = g_get_monotonic_time() / 1e6 + 1.0;

    while (!done)
    {
        fd_set fds;
        struct timeval tv = { 0, 250000 };
        char buffer[64];
        ssize_t count;

        render_picker();

        FD_ZERO(&fds);
        FD_SET(STDIN_FILENO, &fds);
        if (select(STDIN_FILENO + 1, &fds, NULL, NULL, &tv) > 0)
        {
            count = read(STDIN_FILENO, buffer, sizeof(buffer));
            if (count <= 0)
            {
                break;
            }
            for (ssize_t used = 0; used < count && !done;)
            {
                tui_key_t key;
                char c;

                if (buffer[used] == 0x03 || buffer[used] == 0x04)
                {
                    /* Ctrl+C, Ctrl+D */
                    done = true;
                    break;
                }
                used += next_key(buffer + used, count - used, &key, &c);
                result = pick_key(key, c, &done);
            }
        }

        if (g_get_monotonic_time() / 1e6 >= pick.next_refresh)
        {
            pick_refresh();
            pick.next_refresh = g_get_monotonic_time() / 1e6 + 1.0;
        }
    }

    restore();
    tcsetattr(STDIN_FILENO, TCSANOW, &saved);
    g_ptr_array_free(pick.entries, true);
    pick.entries = NULL;

    if (result != NULL && result[0] == 0)
    {
        g_free(result);
        *demo = true;
        return NULL;
    }
    return result;
}
