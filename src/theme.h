/*
 * tio - a serial device I/O tool
 *
 * The colours of the overlay: Monokai, as 24 bit colours.
 *
 * Each value is a list of SGR parameters. Foreground styles leave the
 * background of the line alone.
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 */

#pragma once

/* Background of the box. */
#define THEME_BACKGROUND "48;2;39;40;34"
/* Background of the selected row. */
#define THEME_HIGHLIGHT  "48;2;73;72;62"

#define THEME_TEXT    "38;2;248;248;242"
#define THEME_STRONG  "1;38;2;248;248;242"
#define THEME_COMMENT "38;2;117;113;94"
#define THEME_PINK    "1;38;2;249;38;114"
#define THEME_GREEN   "38;2;166;226;46"
#define THEME_YELLOW  "38;2;230;219;116"
#define THEME_ORANGE  "38;2;253;151;31"
#define THEME_PURPLE  "38;2;174;129;255"
#define THEME_CYAN    "38;2;102;217;239"

/* The selected tab or button. */
#define THEME_BUTTON  "1;38;2;39;40;34;48;2;166;226;46"
/* A selected button that ends something. */
#define THEME_DANGER  "1;38;2;248;248;242;48;2;249;38;114"
