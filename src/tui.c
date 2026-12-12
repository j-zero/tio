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
#include <glib.h>
#include "options.h"
#include "tty.h"
#include "log.h"
#include "theme.h"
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

static void step_baudrate(int step)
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

    if (found > 0)
    {
        option.baudrate = found;
        apply_port();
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
            if (step == 0)
            {
                ui.command = TUI_SEND_PREFIX;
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
        case KEY_PREFIX:
            /* Closes, and the next key is a key command as usual. */
            ui.command = option.prefix_code;
            tui_close();
            break;
        case KEY_CHAR:
            if (c == ' ')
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
            if (item->kind == ITEM_COMMAND)
            {
                char key[24];
                snprintf(key, sizeof(key), "ctrl-%c %c", option.prefix_key, item->key);
                put_column(&line, THEME_CYAN, key, 16);
            }
            else
            {
                char key[24];
                snprintf(key, sizeof(key), "ctrl-%c ctrl-%c", option.prefix_key, option.prefix_key);
                put_column(&line, THEME_CYAN, key, 16);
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
    else if (item->kind == ITEM_COMMAND || item->kind == ITEM_SEND_PREFIX)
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

/* Key and effect pairs, flowed into as many lines as they need. */
static void render_hints(GPtrArray *lines, int inner)
{
    hint_t hints[12];
    int count = 0;
    line_t line;

#define HINT(k, e) hints[count++] = (hint_t) { k, e }
    if (ui.editing)
    {
        HINT("Enter", "set");
        HINT("Backspace", "delete");
        HINT("Ctrl+U", "clear");
        HINT("Esc", "cancel");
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
        HINT("Esc/q", "close");
        HINT("1-3", "tab");
        HINT("?", "keys");
        HINT("b c e f \xe2\x80\xa6", "key commands, as after the prefix");
    }
#undef HINT

    line = line_begin(inner, THEME_BACKGROUND);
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
        /* After the movement keys a new line starts, as in spuk. */
        if (!ui.editing && hints[i].key[0] == 'E' && hints[i].key[1] == 's')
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

    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &size) == 0 && size.ws_row > 0 && size.ws_col > 0)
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

static void render(void)
{
    GPtrArray *lines = g_ptr_array_new_with_free_func(g_free);
    GString *screen = g_string_new(NULL);
    const tab_t *tab = &tabs[ui.tab];
    int inner, room, first, top, left, footer;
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

    /* Lines below the list: about, message, separator, hints, border. */
    footer = 4 + 1 + (ui.message[0] != 0) + 1 + hint_lines(inner) + 1;
    room = MAX(ui.rows - footer, 1);
    first = MAX(ui.selected[ui.tab] + 1 - room, 0);
    /* Keep the heading above the selection in view if possible. */
    if (first > 0 && tab->items[first - 1].kind == ITEM_HEADING && ui.selected[ui.tab] - first + 2 <= room)
    {
        first--;
    }
    for (int i = first; i < tab->count && i < first + room; i++)
    {
        render_item(lines, inner, i);
    }

    render_about(lines, inner);
    if (ui.message[0])
    {
        line_t line = line_begin(inner, THEME_BACKGROUND);
        if (ui.level == TUI_MESSAGE_WARNING)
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
    render_hints(lines, inner);
    border(lines, "\xe2\x95\xb0", "", NULL, NULL, "\xe2\x95\xaf", inner);

    top = MAX(ui.rows - (int) lines->len, 0) / 2 + 1;
    left = MAX(ui.cols - (inner + 2), 0) / 2 + 1;

    /* Synchronized update, so the terminal shows no half drawn box. */
    g_string_append(screen, "\x1b[?2026h\x1b[0m\x1b[2J");
    for (guint i = 0; i < lines->len && (int) i < ui.rows; i++)
    {
        g_string_append_printf(screen, "\x1b[%d;%dH%s", top + i, left, (char *) lines->pdata[i]);
    }
    g_string_append(screen, "\x1b[?2026l");

    fwrite(screen->str, 1, screen->len, stdout);
    fflush(stdout);

    g_string_free(screen, true);
    g_ptr_array_free(lines, true);
}

/*************************************************************************/
/* Interface                                                             */
/*************************************************************************/

static void restore(void)
{
    if (tui_active)
    {
        tui_active = false;
        fputs("\x1b[0m\x1b[?7h\x1b[?25h\x1b[?1049l", stdout);
        fflush(stdout);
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
    ui.message[0] = 0;
    ui.command = 0;
    settle();

    /* Alternate screen, no cursor, no line wrap: what was on the screen
     * comes back on closing. */
    fputs("\x1b[?1049h\x1b[?25l\x1b[?7l", stdout);
    tui_active = true;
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
