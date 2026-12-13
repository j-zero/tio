/*
 * tio - a serial device I/O tool
 *
 * Copyright (c) 2014-2022  Martin Lund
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
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA
 * 02110-1301, USA.
 */

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include "version.h"
#include "config.h"
#include "options.h"
#include "configfile.h"
#include "tty.h"
#include "log.h"
#include "error.h"
#include "print.h"
#include "signals.h"
#include "socket.h"
#include "tui.h"
#include "demo.h"
#include "screen.h"
#include <string.h>

int main(int argc, char *argv[])
{
    int status = 0;

    /* Handle received signals */
    signal_handlers_install();

    /* Add error exit handler */
    atexit(&error_exit);

    /* Parse command-line options (1st pass) */
    options_parse(argc, argv);

    if (option.complete_profiles)
    {
        config_file_show_profiles();
        return status;
    }

    /* Without a device: choose one, or the demo board, and the port
     * settings. What was changed there wins over a profile. */
    struct option_t before = option, chosen = option;
    bool picked = false;
    if (strlen(option.target) == 0 && !option.demo)
    {
        bool demo;
        char *device = tui_pick_device(&demo);

        if (device == NULL && !demo)
        {
            return EXIT_SUCCESS;
        }
        option.demo = demo;
        if (device != NULL)
        {
            option.target = device;
        }
        picked = true;
        chosen = option;
    }

    /* Parse configuration file */
    config_file_parse();

    /* Parse command-line options (2nd pass) */
    options_parse_final(argc, argv);

    if (picked)
    {
        if (chosen.baudrate != before.baudrate)
        {
            option.baudrate = chosen.baudrate;
        }
        if (chosen.databits != before.databits)
        {
            option.databits = chosen.databits;
        }
        if (chosen.parity != before.parity)
        {
            option.parity = chosen.parity;
        }
        if (chosen.stopbits != before.stopbits)
        {
            option.stopbits = chosen.stopbits;
        }
        if (chosen.flow != before.flow)
        {
            option.flow = chosen.flow;
        }
    }

    /* The demo board lives on a pseudo terminal of its own */
    if (option.demo)
    {
        option.target = (char *) demo_start();
        option.auto_connect = AUTO_CONNECT_DIRECT;
        config.device = NULL;
    }

    /* Configure tty device */
    tty_configure();

    /* Disable line buffering in stdout. This is necessary if we
     * want things like local echo to work correctly. */
    setvbuf(stdout, NULL, _IONBF, 0);

    /* Configure input terminal */
    if (isatty(fileno(stdin)))
    {
       stdin_configure();
    }
    else
    {
        // Enter non interactive mode
        interactive_mode = false;
    }

    /* Switch error output format */
    switch_error_output_mode();

    /* Configure output terminal */
    if (isatty(fileno(stdout)))
    {
        stdout_configure();
    }
    else
    {
        // No color when piping
        option.color = -1;
    }

    /* Add log exit handler */
    atexit(&log_exit);

    /* Create log file */
    if (option.log)
    {
        log_open(option.log_filename);
    }

    /* Initialize ANSI text formatting (colors etc.) */
    print_init_ansi_formatting();

    /* Change error printing mode */
    error_enter_session_mode();

    /* Keep a model of the screen, so the overlay can show the session
     * going on behind it */
    if (interactive_mode)
    {
        screen_start();
    }

    /* Print launch hints */
    tio_printf("tio %s", VERSION);
    if (interactive_mode)
    {
        tio_printf("Press ctrl-%c q to quit, ctrl-space for the menu", option.prefix_key);
    } else
    {
        tio_printf("Non-interactive mode enabled");
        tio_printf("Press ctrl-c to quit");
    }

    if (option.demo)
    {
        tio_printf("Demo mode: a simulated board on %s, 115200 8N1", option.target);
    }

    /* Open socket */
    if (option.socket)
    {
        socket_configure();
    }

    /* Spawn input handling into separate thread */
    tty_input_thread_create();

    /* Wait for input to be ready */
    tty_input_thread_wait_ready();

    /* Connect to tty device */
    if (option.no_reconnect)
    {
        tty_search();
        status = tty_connect();
    }
    else
    {
        /* Enter connect loop */
        while (true)
        {
            tty_wait_for_device();
            tty_connect();
        }
    }

    return status;
}
