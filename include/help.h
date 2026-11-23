/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Chris <goabonga@pm.me> */

#ifndef PASS_GPD_HELP_H
#define PASS_GPD_HELP_H

#include "config.h"

#include <ctui/helpview.h>
#include <curses.h>
#include <stdbool.h>

/* The keyboard shortcuts dialog, opened with F1 or ?. */
typedef struct pass_gpd_help {
	ctui_helpview view;
	bool open;
} pass_gpd_help;

/* Lists the shortcuts of config from now on (NULL: the defaults); config
 * must outlive the dialog. */
void pass_gpd_help_bind(const pass_gpd_config *config);

/* Opens the dialog, scrolled to the top. */
void pass_gpd_help_open(pass_gpd_help *help);

/* Feeds a key to the open dialog: the help shortcuts, Esc, Enter, q, ? and
 * Ctrl-C close it, the others scroll it. */
void pass_gpd_help_key(pass_gpd_help *help, int key, int lines, int cols);

/* Feeds a mouse event at screen cell (y, x): a left press on the close
 * button closes the dialog, the wheel scrolls it. */
void pass_gpd_help_mouse(pass_gpd_help *help, int y, int x, mmask_t bstate,
			 int lines, int cols);

void pass_gpd_help_draw(const pass_gpd_help *help);

#endif /* PASS_GPD_HELP_H */
