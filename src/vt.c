/*
 * tio - a serial device I/O tool
 *
 * A small model of a terminal screen: enough of VT100/xterm to draw what is
 * behind the overlay. Text with UTF-8 and wide characters, colours (16, 256
 * and 24 bit) and attributes, cursor movement, erasing, inserting and
 * deleting, scroll regions and the alternate screen. Anything else is parsed
 * and ignored.
 *
 * Like tio's terminal, which is raw, a line feed only moves down.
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

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "vt.h"

#define COLOR_DEFAULT       0u
#define COLOR_INDEXED(n)    (0x01000000u | (uint32_t) (n))
#define COLOR_RGB(r, g, b)  (0x02000000u | ((uint32_t) (r) << 16) | ((uint32_t) (g) << 8) | (uint32_t) (b))
#define COLOR_KIND(c)       ((c) >> 24)

#define ATTR_BOLD       0x01
#define ATTR_DIM        0x02
#define ATTR_ITALIC     0x04
#define ATTR_UNDERLINE  0x08
#define ATTR_BLINK      0x10
#define ATTR_REVERSE    0x20
#define ATTR_INVISIBLE  0x40
#define ATTR_STRIKE     0x80

/* The right half of a wide character. */
#define WIDE_TAIL 0xffffffffu

#define MAX_PARAMS 16

typedef struct
{
    uint32_t ch;    /* 0 is blank */
    uint32_t fg, bg;
    uint8_t attr;
} cell_t;

typedef enum
{
    STATE_GROUND,
    STATE_ESCAPE,
    STATE_ESCAPE_SKIP,  /* ESC ( B and the like: one more byte */
    STATE_CSI,
    STATE_OSC,
    STATE_STRING,       /* DCS, SOS, PM, APC: until ST */
    STATE_STRING_ESCAPE,
} state_t;

struct vt
{
    int rows, cols;
    cell_t *screen;     /* the one shown: primary or alternate */
    cell_t *primary, *alternate;
    bool on_alternate;

    int x, y;
    bool wrap_pending;
    int top, bottom;    /* scroll region, inclusive */
    cell_t pen;
    bool autowrap;

    int saved_x, saved_y;
    cell_t saved_pen;

    /* Parser */
    state_t state;
    int params[MAX_PARAMS];
    int count;
    bool have_param;
    char private;
    uint32_t codepoint;
    int continuation;
};

/*************************************************************************/
/* Cells                                                                 */
/*************************************************************************/

static cell_t blank(const vt_t *vt)
{
    /* Erasing uses the background of the pen, as xterm does. */
    cell_t cell = { 0, COLOR_DEFAULT, vt->pen.bg, 0 };
    return cell;
}

static cell_t *at(vt_t *vt, int y, int x)
{
    return &vt->screen[y * vt->cols + x];
}

static void clear_cells(vt_t *vt, int y, int from, int to)
{
    cell_t empty = blank(vt);

    from = CLAMP(from, 0, vt->cols);
    to = CLAMP(to, 0, vt->cols);
    for (int x = from; x < to; x++)
    {
        *at(vt, y, x) = empty;
    }
}

static void clear_rows(vt_t *vt, int from, int to)
{
    for (int y = MAX(from, 0); y < MIN(to, vt->rows); y++)
    {
        clear_cells(vt, y, 0, vt->cols);
    }
}

static cell_t *new_screen(int rows, int cols)
{
    cell_t *cells = g_new0(cell_t, (size_t) rows * cols);
    return cells;
}

/* Moves rows top..bottom of the region up by n, blanks coming in below. */
static void scroll_up(vt_t *vt, int top, int bottom, int n)
{
    int height = bottom - top + 1;

    n = MIN(n, height);
    if (n <= 0)
    {
        return;
    }
    memmove(at(vt, top, 0), at(vt, top + n, 0), sizeof(cell_t) * vt->cols * (height - n));
    clear_rows(vt, bottom - n + 1, bottom + 1);
}

static void scroll_down(vt_t *vt, int top, int bottom, int n)
{
    int height = bottom - top + 1;

    n = MIN(n, height);
    if (n <= 0)
    {
        return;
    }
    memmove(at(vt, top + n, 0), at(vt, top, 0), sizeof(cell_t) * vt->cols * (height - n));
    clear_rows(vt, top, top + n);
}

/*************************************************************************/
/* Cursor                                                                */
/*************************************************************************/

static void move_to(vt_t *vt, int y, int x)
{
    vt->y = CLAMP(y, 0, vt->rows - 1);
    vt->x = CLAMP(x, 0, vt->cols - 1);
    vt->wrap_pending = false;
}

static void line_feed(vt_t *vt)
{
    vt->wrap_pending = false;
    if (vt->y == vt->bottom)
    {
        scroll_up(vt, vt->top, vt->bottom, 1);
    }
    else if (vt->y < vt->rows - 1)
    {
        vt->y++;
    }
}

static void reverse_line_feed(vt_t *vt)
{
    vt->wrap_pending = false;
    if (vt->y == vt->top)
    {
        scroll_down(vt, vt->top, vt->bottom, 1);
    }
    else if (vt->y > 0)
    {
        vt->y--;
    }
}

static void save_cursor(vt_t *vt)
{
    vt->saved_x = vt->x;
    vt->saved_y = vt->y;
    vt->saved_pen = vt->pen;
}

static void restore_cursor(vt_t *vt)
{
    vt->pen = vt->saved_pen;
    move_to(vt, vt->saved_y, vt->saved_x);
}

/*************************************************************************/
/* Text                                                                  */
/*************************************************************************/

static void put(vt_t *vt, uint32_t ch)
{
    int width = g_unichar_iswide(ch) ? 2 : 1;
    cell_t cell = vt->pen;

    if (g_unichar_iszerowidth(ch))
    {
        return;
    }

    if (vt->wrap_pending || vt->x + width > vt->cols)
    {
        if (vt->autowrap)
        {
            vt->x = 0;
            line_feed(vt);
        }
        else
        {
            vt->x = vt->cols - width;
        }
        vt->wrap_pending = false;
    }

    cell.ch = ch;
    *at(vt, vt->y, vt->x) = cell;
    if (width == 2 && vt->x + 1 < vt->cols)
    {
        cell.ch = WIDE_TAIL;
        *at(vt, vt->y, vt->x + 1) = cell;
    }

    if (vt->x + width >= vt->cols)
    {
        vt->x = vt->cols - 1;
        vt->wrap_pending = true;
    }
    else
    {
        vt->x += width;
    }
}

static void insert_blanks(vt_t *vt, int n)
{
    n = MIN(n, vt->cols - vt->x);
    memmove(at(vt, vt->y, vt->x + n), at(vt, vt->y, vt->x), sizeof(cell_t) * (vt->cols - vt->x - n));
    clear_cells(vt, vt->y, vt->x, vt->x + n);
}

static void delete_chars(vt_t *vt, int n)
{
    n = MIN(n, vt->cols - vt->x);
    memmove(at(vt, vt->y, vt->x), at(vt, vt->y, vt->x + n), sizeof(cell_t) * (vt->cols - vt->x - n));
    clear_cells(vt, vt->y, vt->cols - n, vt->cols);
}

/*************************************************************************/
/* Modes                                                                 */
/*************************************************************************/

static void use_alternate(vt_t *vt, bool alternate, bool clear)
{
    if (alternate == vt->on_alternate)
    {
        return;
    }
    vt->on_alternate = alternate;
    vt->screen = alternate ? vt->alternate : vt->primary;
    if (alternate && clear)
    {
        clear_rows(vt, 0, vt->rows);
    }
}

static void set_mode(vt_t *vt, int mode, bool on)
{
    if (vt->private != '?')
    {
        return;
    }
    switch (mode)
    {
        case 7:
            vt->autowrap = on;
            break;
        case 47:
        case 1047:
            use_alternate(vt, on, true);
            break;
        case 1049:
            if (on)
            {
                save_cursor(vt);
                use_alternate(vt, true, true);
            }
            else
            {
                use_alternate(vt, false, false);
                restore_cursor(vt);
            }
            break;
        default:
            break;
    }
}

static void reset(vt_t *vt)
{
    cell_t pen = { 0, COLOR_DEFAULT, COLOR_DEFAULT, 0 };

    vt->pen = pen;
    vt->saved_pen = pen;
    vt->saved_x = vt->saved_y = 0;
    use_alternate(vt, false, false);
    vt->top = 0;
    vt->bottom = vt->rows - 1;
    vt->autowrap = true;
    clear_rows(vt, 0, vt->rows);
    move_to(vt, 0, 0);
}

/*************************************************************************/
/* SGR                                                                   */
/*************************************************************************/

static void sgr(vt_t *vt)
{
    static const uint8_t attributes[10] =
    {
        0, ATTR_BOLD, ATTR_DIM, ATTR_ITALIC, ATTR_UNDERLINE, ATTR_BLINK, ATTR_BLINK,
        ATTR_REVERSE, ATTR_INVISIBLE, ATTR_STRIKE,
    };
    int count = MAX(vt->count, 1);

    for (int i = 0; i < count; i++)
    {
        int p = vt->params[i];

        if (p == 0)
        {
            vt->pen.attr = 0;
            vt->pen.fg = vt->pen.bg = COLOR_DEFAULT;
        }
        else if (p >= 1 && p <= 9)
        {
            vt->pen.attr |= attributes[p];
        }
        else if (p == 21 || p == 22)
        {
            vt->pen.attr &= ~(ATTR_BOLD | ATTR_DIM);
        }
        else if (p >= 23 && p <= 29)
        {
            static const uint8_t off[7] =
            {
                ATTR_ITALIC, ATTR_UNDERLINE, ATTR_BLINK, 0, ATTR_REVERSE, ATTR_INVISIBLE, ATTR_STRIKE,
            };
            vt->pen.attr &= ~off[p - 23];
        }
        else if (p >= 30 && p <= 37)
        {
            vt->pen.fg = COLOR_INDEXED(p - 30);
        }
        else if (p >= 40 && p <= 47)
        {
            vt->pen.bg = COLOR_INDEXED(p - 40);
        }
        else if (p >= 90 && p <= 97)
        {
            vt->pen.fg = COLOR_INDEXED(p - 90 + 8);
        }
        else if (p >= 100 && p <= 107)
        {
            vt->pen.bg = COLOR_INDEXED(p - 100 + 8);
        }
        else if (p == 39)
        {
            vt->pen.fg = COLOR_DEFAULT;
        }
        else if (p == 49)
        {
            vt->pen.bg = COLOR_DEFAULT;
        }
        else if ((p == 38 || p == 48) && i + 1 < count)
        {
            uint32_t color = COLOR_DEFAULT;

            if (vt->params[i + 1] == 5 && i + 2 < count)
            {
                color = COLOR_INDEXED(vt->params[i + 2] & 0xff);
                i += 2;
            }
            else if (vt->params[i + 1] == 2 && i + 4 < count)
            {
                color = COLOR_RGB(vt->params[i + 2] & 0xff, vt->params[i + 3] & 0xff, vt->params[i + 4] & 0xff);
                i += 4;
            }
            else
            {
                break;
            }
            if (p == 38)
            {
                vt->pen.fg = color;
            }
            else
            {
                vt->pen.bg = color;
            }
        }
    }
}

/*************************************************************************/
/* CSI                                                                   */
/*************************************************************************/

/* Parameter i, with `fallback` for missing or 0. */
static int param(const vt_t *vt, int i, int fallback)
{
    if (i >= vt->count || vt->params[i] == 0)
    {
        return fallback;
    }
    return vt->params[i];
}

static void csi(vt_t *vt, char final)
{
    int n = param(vt, 0, 1);

    if (vt->private && vt->private != '?' && final != 'm')
    {
        /* >, = and < sequences ask things; nothing to show. */
        return;
    }

    switch (final)
    {
        case '@':
            insert_blanks(vt, n);
            break;
        case 'A':
            move_to(vt, MAX(vt->y - n, vt->y >= vt->top ? vt->top : 0), vt->x);
            break;
        case 'B':
            move_to(vt, MIN(vt->y + n, vt->y <= vt->bottom ? vt->bottom : vt->rows - 1), vt->x);
            break;
        case 'C':
            move_to(vt, vt->y, vt->x + n);
            break;
        case 'D':
            move_to(vt, vt->y, vt->x - n);
            break;
        case 'E':
            move_to(vt, vt->y + n, 0);
            break;
        case 'F':
            move_to(vt, vt->y - n, 0);
            break;
        case 'G':
        case '`':
            move_to(vt, vt->y, n - 1);
            break;
        case 'H':
        case 'f':
            move_to(vt, param(vt, 0, 1) - 1, param(vt, 1, 1) - 1);
            break;
        case 'd':
            move_to(vt, n - 1, vt->x);
            break;
        case 'J':
            switch (vt->count ? vt->params[0] : 0)
            {
                case 0:
                    clear_cells(vt, vt->y, vt->x, vt->cols);
                    clear_rows(vt, vt->y + 1, vt->rows);
                    break;
                case 1:
                    clear_rows(vt, 0, vt->y);
                    clear_cells(vt, vt->y, 0, vt->x + 1);
                    break;
                case 2:
                case 3:
                    clear_rows(vt, 0, vt->rows);
                    break;
            }
            break;
        case 'K':
            switch (vt->count ? vt->params[0] : 0)
            {
                case 0:
                    clear_cells(vt, vt->y, vt->x, vt->cols);
                    break;
                case 1:
                    clear_cells(vt, vt->y, 0, vt->x + 1);
                    break;
                case 2:
                    clear_cells(vt, vt->y, 0, vt->cols);
                    break;
            }
            break;
        case 'L':
            if (vt->y >= vt->top && vt->y <= vt->bottom)
            {
                scroll_down(vt, vt->y, vt->bottom, n);
            }
            break;
        case 'M':
            if (vt->y >= vt->top && vt->y <= vt->bottom)
            {
                scroll_up(vt, vt->y, vt->bottom, n);
            }
            break;
        case 'P':
            delete_chars(vt, n);
            break;
        case 'X':
            clear_cells(vt, vt->y, vt->x, vt->x + n);
            break;
        case 'S':
            scroll_up(vt, vt->top, vt->bottom, n);
            break;
        case 'T':
            scroll_down(vt, vt->top, vt->bottom, n);
            break;
        case 'm':
            if (vt->private == 0)
            {
                sgr(vt);
            }
            break;
        case 'r':
        {
            int top = param(vt, 0, 1) - 1;
            int bottom = param(vt, 1, vt->rows) - 1;
            if (top < bottom && bottom < vt->rows)
            {
                vt->top = top;
                vt->bottom = bottom;
            }
            else
            {
                vt->top = 0;
                vt->bottom = vt->rows - 1;
            }
            move_to(vt, 0, 0);
            break;
        }
        case 's':
            save_cursor(vt);
            break;
        case 'u':
            restore_cursor(vt);
            break;
        case 'h':
        case 'l':
            for (int i = 0; i < MAX(vt->count, 1); i++)
            {
                set_mode(vt, vt->params[i], final == 'h');
            }
            break;
        default:
            break;
    }
}

/*************************************************************************/
/* Parser                                                                */
/*************************************************************************/

static void control(vt_t *vt, unsigned char c)
{
    switch (c)
    {
        case '\b':
            if (vt->x > 0)
            {
                move_to(vt, vt->y, vt->x - 1);
            }
            break;
        case '\t':
            move_to(vt, vt->y, MIN((vt->x / 8 + 1) * 8, vt->cols - 1));
            break;
        case '\n':
        case '\v':
        case '\f':
            line_feed(vt);
            break;
        case '\r':
            vt->x = 0;
            vt->wrap_pending = false;
            break;
        case 0x1b:
            vt->state = STATE_ESCAPE;
            break;
        default:
            /* BEL, SO, SI and the rest show nothing */
            break;
    }
}

static void escape(vt_t *vt, unsigned char c)
{
    vt->state = STATE_GROUND;

    switch (c)
    {
        case '[':
            vt->state = STATE_CSI;
            vt->count = 0;
            vt->have_param = false;
            vt->private = 0;
            memset(vt->params, 0, sizeof(vt->params));
            break;
        case ']':
            vt->state = STATE_OSC;
            break;
        case 'P':
        case 'X':
        case '^':
        case '_':
            vt->state = STATE_STRING;
            break;
        case '(':
        case ')':
        case '*':
        case '+':
        case '#':
        case '%':
            vt->state = STATE_ESCAPE_SKIP;
            break;
        case '7':
            save_cursor(vt);
            break;
        case '8':
            restore_cursor(vt);
            break;
        case 'D':
            line_feed(vt);
            break;
        case 'E':
            vt->x = 0;
            line_feed(vt);
            break;
        case 'M':
            reverse_line_feed(vt);
            break;
        case 'c':
            reset(vt);
            break;
        default:
            break;
    }
}

static void csi_byte(vt_t *vt, unsigned char c)
{
    if (c >= '0' && c <= '9')
    {
        if (vt->count == 0)
        {
            vt->count = 1;
        }
        if (vt->count <= MAX_PARAMS)
        {
            int *p = &vt->params[vt->count - 1];
            *p = MIN(*p * 10 + (c - '0'), 99999);
        }
    }
    else if (c == ';' || c == ':')
    {
        if (vt->count == 0)
        {
            vt->count = 1;
        }
        if (vt->count < MAX_PARAMS)
        {
            vt->count++;
        }
    }
    else if (c >= '<' && c <= '?')
    {
        vt->private = c;
    }
    else if (c >= 0x40 && c <= 0x7e)
    {
        vt->state = STATE_GROUND;
        csi(vt, c);
    }
    else if (c < 0x20)
    {
        control(vt, c);
    }
    /* Intermediate bytes (0x20 to 0x2f) are ignored. */
}

static void feed_byte(vt_t *vt, unsigned char c)
{
    switch (vt->state)
    {
        case STATE_ESCAPE:
            escape(vt, c);
            return;
        case STATE_ESCAPE_SKIP:
            vt->state = STATE_GROUND;
            return;
        case STATE_CSI:
            csi_byte(vt, c);
            return;
        case STATE_OSC:
            if (c == '\a')
            {
                vt->state = STATE_GROUND;
            }
            else if (c == 0x1b)
            {
                vt->state = STATE_STRING_ESCAPE;
            }
            return;
        case STATE_STRING:
            if (c == 0x1b)
            {
                vt->state = STATE_STRING_ESCAPE;
            }
            return;
        case STATE_STRING_ESCAPE:
            /* ESC \ ends the string; anything else starts a new sequence. */
            vt->state = STATE_GROUND;
            if (c != '\\')
            {
                escape(vt, c);
            }
            return;
        case STATE_GROUND:
            break;
    }

    /* UTF-8 */
    if (vt->continuation > 0)
    {
        if ((c & 0xc0) == 0x80)
        {
            vt->codepoint = (vt->codepoint << 6) | (c & 0x3f);
            if (--vt->continuation == 0)
            {
                put(vt, vt->codepoint);
            }
            return;
        }
        /* A broken sequence: show a replacement and go on with this byte. */
        vt->continuation = 0;
        put(vt, 0xfffd);
    }

    if (c < 0x20 || c == 0x7f)
    {
        control(vt, c);
    }
    else if (c < 0x80)
    {
        put(vt, c);
    }
    else if ((c & 0xe0) == 0xc0)
    {
        vt->codepoint = c & 0x1f;
        vt->continuation = 1;
    }
    else if ((c & 0xf0) == 0xe0)
    {
        vt->codepoint = c & 0x0f;
        vt->continuation = 2;
    }
    else if ((c & 0xf8) == 0xf0)
    {
        vt->codepoint = c & 0x07;
        vt->continuation = 3;
    }
    else
    {
        /* Not UTF-8 at all, such as noise from a wrong baud rate. */
        put(vt, 0xfffd);
    }
}

/*************************************************************************/
/* Interface                                                             */
/*************************************************************************/

vt_t *vt_new(int rows, int cols)
{
    vt_t *vt = g_new0(vt_t, 1);

    vt->rows = MAX(rows, 1);
    vt->cols = MAX(cols, 1);
    vt->primary = new_screen(vt->rows, vt->cols);
    vt->alternate = new_screen(vt->rows, vt->cols);
    vt->screen = vt->primary;
    reset(vt);
    return vt;
}

void vt_free(vt_t *vt)
{
    if (vt)
    {
        g_free(vt->primary);
        g_free(vt->alternate);
        g_free(vt);
    }
}

/* Keeps the top left of a screen; rows are dropped from the top as far as
 * needed to keep the cursor row. */
static cell_t *resized(const cell_t *old, int old_rows, int old_cols, int rows, int cols, int shift)
{
    cell_t *cells = new_screen(rows, cols);

    for (int y = 0; y < rows; y++)
    {
        int from = y + shift;
        if (from < 0 || from >= old_rows)
        {
            continue;
        }
        memcpy(&cells[y * cols], &old[from * old_cols], sizeof(cell_t) * MIN(cols, old_cols));
    }
    return cells;
}

void vt_resize(vt_t *vt, int rows, int cols)
{
    int shift;
    cell_t *primary, *alternate;

    rows = MAX(rows, 1);
    cols = MAX(cols, 1);
    if (rows == vt->rows && cols == vt->cols)
    {
        return;
    }

    shift = MAX(vt->y - (rows - 1), 0);
    primary = resized(vt->primary, vt->rows, vt->cols, rows, cols, shift);
    alternate = resized(vt->alternate, vt->rows, vt->cols, rows, cols, shift);
    g_free(vt->primary);
    g_free(vt->alternate);
    vt->primary = primary;
    vt->alternate = alternate;
    vt->screen = vt->on_alternate ? alternate : primary;

    vt->rows = rows;
    vt->cols = cols;
    vt->top = 0;
    vt->bottom = rows - 1;
    move_to(vt, vt->y - shift, vt->x);
    vt->saved_y = CLAMP(vt->saved_y - shift, 0, rows - 1);
    vt->saved_x = MIN(vt->saved_x, cols - 1);
}

void vt_feed(vt_t *vt, const char *data, size_t count)
{
    for (size_t i = 0; i < count; i++)
    {
        feed_byte(vt, (unsigned char) data[i]);
    }
}

void vt_move_cursor(vt_t *vt, int row, int col)
{
    move_to(vt, row, col);
}

static void append_color(GString *out, uint32_t color, bool foreground)
{
    uint32_t value = color & 0xffffff;

    switch (COLOR_KIND(color))
    {
        case 1:
            if (value < 8)
            {
                g_string_append_printf(out, ";%u", (foreground ? 30 : 40) + value);
            }
            else if (value < 16)
            {
                g_string_append_printf(out, ";%u", (foreground ? 90 : 100) + value - 8);
            }
            else
            {
                g_string_append_printf(out, ";%d;5;%u", foreground ? 38 : 48, value);
            }
            break;
        case 2:
            g_string_append_printf(out, ";%d;2;%u;%u;%u", foreground ? 38 : 48,
                                   value >> 16, (value >> 8) & 0xff, value & 0xff);
            break;
        default:
            break;
    }
}

static void append_style(GString *out, const cell_t *cell)
{
    static const struct { uint8_t attr; int code; } codes[] =
    {
        { ATTR_BOLD, 1 }, { ATTR_DIM, 2 }, { ATTR_ITALIC, 3 }, { ATTR_UNDERLINE, 4 },
        { ATTR_BLINK, 5 }, { ATTR_REVERSE, 7 }, { ATTR_INVISIBLE, 8 }, { ATTR_STRIKE, 9 },
    };

    g_string_append(out, "\x1b[0");
    for (size_t i = 0; i < G_N_ELEMENTS(codes); i++)
    {
        if (cell->attr & codes[i].attr)
        {
            g_string_append_printf(out, ";%d", codes[i].code);
        }
    }
    g_string_append(out, "m");
    /* Colours in a sequence of their own: some terminals take only 16
     * parameters per sequence. */
    if (cell->fg != COLOR_DEFAULT || cell->bg != COLOR_DEFAULT)
    {
        /* Starting with the defaults, as an empty first parameter would
         * mean 0 and undo the attributes. */
        g_string_append(out, "\x1b[39;49");
        append_color(out, cell->fg, true);
        append_color(out, cell->bg, false);
        g_string_append(out, "m");
    }
}

void vt_render(vt_t *vt, GString *out)
{
    for (int y = 0; y < vt->rows; y++)
    {
        const cell_t *previous = NULL;

        g_string_append_printf(out, "\x1b[%d;1H", y + 1);
        for (int x = 0; x < vt->cols; x++)
        {
            const cell_t *cell = at(vt, y, x);

            if (cell->ch == WIDE_TAIL)
            {
                continue;
            }
            if (previous == NULL || previous->attr != cell->attr || previous->fg != cell->fg ||
                previous->bg != cell->bg)
            {
                append_style(out, cell);
            }
            previous = cell;

            if (cell->ch == 0 || (cell->attr & ATTR_INVISIBLE))
            {
                g_string_append_c(out, ' ');
            }
            else
            {
                g_string_append_unichar(out, cell->ch);
            }
        }
    }
    g_string_append(out, "\x1b[0m");
}
