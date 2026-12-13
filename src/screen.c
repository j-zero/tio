/*
 * tio - a serial device I/O tool
 *
 * The screen behind the overlay.
 *
 * stdout and stderr of tio become a pseudo terminal. A thread reads what tio
 * prints there, passes it on to the terminal unchanged and feeds it to a
 * model of the screen (vt.c). While the overlay is open, the terminal shows
 * its alternate screen with the model drawn as background and the overlay on
 * top, redrawn as the session goes on. On closing, the terminal returns to
 * its normal screen and gets what came meanwhile, so the screen and the
 * scrollback end up exactly as without the overlay.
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

#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <termios.h>
#include <unistd.h>
#include <glib.h>
#include "screen.h"
#include "vt.h"
#include "tui.h"

/* What came while the overlay was open, at most; more is passed on at once
 * when it closes. */
#define PENDING_MAX (16 * 1024 * 1024)

static bool active = false;
static int terminal_fd = STDOUT_FILENO;
static int master_fd = -1;
static int slave_fd = -1;
static vt_t *vt = NULL;
static int rows, cols;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_t thread;
static bool overlay = false;
static bool stopped = false;
static GByteArray *pending = NULL;
static volatile bool changed = false;
static bool cursor_hidden = false;

static void write_all(int fd, const void *data, size_t count)
{
    const char *p = data;

    while (count > 0)
    {
        ssize_t written = write(fd, p, count);
        if (written < 0)
        {
            if (errno == EINTR || errno == EAGAIN)
            {
                continue;
            }
            return;
        }
        p += written;
        count -= written;
    }
}

static void terminal_size(int *r, int *c)
{
    struct winsize size;

    if (ioctl(terminal_fd, TIOCGWINSZ, &size) == 0 && size.ws_row > 0 && size.ws_col > 0)
    {
        *r = size.ws_row;
        *c = size.ws_col;
    }
    else
    {
        *r = 24;
        *c = 80;
    }
}

/* With the lock held: follows the size of the terminal. */
static void follow_size(void)
{
    int r, c;

    terminal_size(&r, &c);
    if (r != rows || c != cols)
    {
        struct winsize size = { r, c, 0, 0 };

        rows = r;
        cols = c;
        vt_resize(vt, rows, cols);
        ioctl(master_fd, TIOCSWINSZ, &size);
        changed = true;
    }
}

/* With the lock held: what tio printed. */
static void take(const char *data, size_t count)
{
    vt_feed(vt, data, count);

    /* Whether the session hides the cursor, for after the overlay. */
    for (size_t i = 0; i + 5 < count; i++)
    {
        if (memcmp(data + i, "\x1b[?25", 5) == 0)
        {
            if (data[i + 5] == 'l')
            {
                cursor_hidden = true;
            }
            else if (data[i + 5] == 'h')
            {
                cursor_hidden = false;
            }
        }
    }

    if (overlay)
    {
        if (pending->len + count <= PENDING_MAX)
        {
            g_byte_array_append(pending, (const guint8 *) data, count);
        }
        changed = true;
    }
    else
    {
        write_all(terminal_fd, data, count);
    }
}

static void *screen_thread(void *arg)
{
    char buffer[8192];

    (void) arg;

    while (true)
    {
        fd_set fds;
        struct timeval tv = { 0, 250000 };
        ssize_t count = 0;

        FD_ZERO(&fds);
        FD_SET(master_fd, &fds);
        if (select(master_fd + 1, &fds, NULL, NULL, &tv) > 0)
        {
            count = read(master_fd, buffer, sizeof(buffer));
        }

        pthread_mutex_lock(&lock);
        if (stopped)
        {
            pthread_mutex_unlock(&lock);
            break;
        }
        if (count > 0)
        {
            take(buffer, count);
        }
        follow_size();
        pthread_mutex_unlock(&lock);
    }
    return NULL;
}

/* Asks the terminal where the cursor is, so the model starts there. */
static bool cursor_position(int *row, int *col)
{
    char reply[32];
    size_t length = 0;

    write_all(terminal_fd, "\x1b[6n", 4);
    while (length < sizeof(reply) - 1)
    {
        fd_set fds;
        struct timeval tv = { 0, 300000 };

        FD_ZERO(&fds);
        FD_SET(STDIN_FILENO, &fds);
        if (select(STDIN_FILENO + 1, &fds, NULL, NULL, &tv) <= 0 ||
            read(STDIN_FILENO, &reply[length], 1) != 1)
        {
            return false;
        }
        if (reply[length++] == 'R')
        {
            break;
        }
    }
    reply[length] = 0;

    char *start = strstr(reply, "\x1b[");
    return start && sscanf(start, "\x1b[%d;%dR", row, col) == 2;
}

/* At exit: everything printed reaches the terminal, and later output goes
 * there directly. */
static void screen_stop(void)
{
    char buffer[8192];
    ssize_t count;

    if (!active)
    {
        return;
    }

    pthread_mutex_lock(&lock);
    if (overlay)
    {
        pthread_mutex_unlock(&lock);
        screen_overlay_end();
        tui_active = false;
        pthread_mutex_lock(&lock);
    }

    /* Collect what is still on its way. */
    fcntl(master_fd, F_SETFL, fcntl(master_fd, F_GETFL) | O_NONBLOCK);
    while ((count = read(master_fd, buffer, sizeof(buffer))) > 0)
    {
        write_all(terminal_fd, buffer, count);
    }

    dup2(terminal_fd, STDOUT_FILENO);
    dup2(terminal_fd, STDERR_FILENO);
    stopped = true;
    active = false;
    pthread_mutex_unlock(&lock);
}

bool screen_start(void)
{
    struct termios raw;
    int row = 1, col = 1;
    char *name;

    if (active || !isatty(STDOUT_FILENO))
    {
        return active;
    }

    master_fd = posix_openpt(O_RDWR | O_NOCTTY);
    if (master_fd < 0 || grantpt(master_fd) != 0 || unlockpt(master_fd) != 0 ||
        (name = ptsname(master_fd)) == NULL)
    {
        goto fail;
    }
    slave_fd = open(name, O_RDWR | O_NOCTTY);
    if (slave_fd < 0 || tcgetattr(slave_fd, &raw) != 0)
    {
        goto fail;
    }
    /* Bytes pass unchanged: the terminal behind is raw already. */
    cfmakeraw(&raw);
    tcsetattr(slave_fd, TCSANOW, &raw);

    terminal_fd = dup(STDOUT_FILENO);
    if (terminal_fd < 0)
    {
        goto fail;
    }

    terminal_size(&rows, &cols);
    {
        struct winsize size = { rows, cols, 0, 0 };
        ioctl(master_fd, TIOCSWINSZ, &size);
    }
    vt = vt_new(rows, cols);
    pending = g_byte_array_new();

    if (cursor_position(&row, &col))
    {
        vt_move_cursor(vt, row - 1, col - 1);
    }

    fflush(stdout);
    fflush(stderr);
    if (dup2(slave_fd, STDOUT_FILENO) < 0 || dup2(slave_fd, STDERR_FILENO) < 0)
    {
        dup2(terminal_fd, STDOUT_FILENO);
        goto fail;
    }

    if (pthread_create(&thread, NULL, screen_thread, NULL) != 0)
    {
        dup2(terminal_fd, STDOUT_FILENO);
        dup2(terminal_fd, STDERR_FILENO);
        goto fail;
    }
    pthread_detach(thread);

    active = true;
    atexit(screen_stop);
    return true;

fail:
    if (master_fd >= 0)
    {
        close(master_fd);
    }
    if (slave_fd >= 0)
    {
        close(slave_fd);
    }
    if (terminal_fd != STDOUT_FILENO && terminal_fd >= 0)
    {
        close(terminal_fd);
    }
    terminal_fd = STDOUT_FILENO;
    master_fd = slave_fd = -1;
    return false;
}

bool screen_active(void)
{
    return active;
}

int screen_terminal_fd(void)
{
    return terminal_fd;
}

void screen_overlay_begin(void)
{
    if (!active)
    {
        return;
    }
    pthread_mutex_lock(&lock);
    overlay = true;
    g_byte_array_set_size(pending, 0);
    /* The normal screen keeps the session as it is. */
    const char *enter = "\x1b[?1049h\x1b[?25l\x1b[?7l";
    write_all(terminal_fd, enter, strlen(enter));
    changed = true;
    pthread_mutex_unlock(&lock);
}

void screen_overlay_draw(const char *text, size_t length)
{
    GString *out = g_string_sized_new(rows * cols * 4 + length + 64);

    pthread_mutex_lock(&lock);
    if (!overlay)
    {
        pthread_mutex_unlock(&lock);
        g_string_free(out, true);
        return;
    }
    follow_size();
    changed = false;

    /* Synchronized update, so the terminal shows no half drawn screen. */
    g_string_append(out, "\x1b[?2026h");
    vt_render(vt, out);
    g_string_append_len(out, text, length);
    g_string_append(out, "\x1b[0m\x1b[?2026l");
    write_all(terminal_fd, out->str, out->len);
    pthread_mutex_unlock(&lock);

    g_string_free(out, true);
}

void screen_overlay_end(void)
{
    if (!active)
    {
        return;
    }
    pthread_mutex_lock(&lock);
    if (overlay)
    {
        overlay = false;
        const char *leave = "\x1b[0m\x1b[?7h\x1b[?1049l";
        write_all(terminal_fd, leave, strlen(leave));
        if (!cursor_hidden)
        {
            write_all(terminal_fd, "\x1b[?25h", strlen("\x1b[?25h"));
        }
        /* What came meanwhile, as if the overlay had never been there. */
        write_all(terminal_fd, pending->data, pending->len);
        g_byte_array_set_size(pending, 0);
    }
    pthread_mutex_unlock(&lock);
}

bool screen_changed(void)
{
    return changed;
}
