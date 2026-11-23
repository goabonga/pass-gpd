/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Chris <goabonga@pm.me> */

#include "pass-gpd.h"

#include <ctui/statusbar.h>
#include <ctui/tabbar.h>
#include <ctui/text.h>
#include <ctui/theme.h>
#include <curses.h>
#include <locale.h>
#include <stdbool.h>
#include <stdio.h>
#include <unistd.h>

#define BRAND_UNICODE "\xef\x80\xa3" /* a padlock (Nerd Fonts) */
#define BRAND_ASCII "[#]"
#define CTRL_Q 17

/* The brand on green and its divider into the bar. */
static void draw_brand(const char *lock)
{
	const ctui_palette *palette = ctui_theme_palette();
	char text[32];

	snprintf(text, sizeof(text), " %s ", lock);
	int x = ctui_put(0, 0, COLS, text,
			 ctui_attr_color(palette->dark, palette->green));
	ctui_put(0, x, COLS - x, ctui_theme_glyphs()->hard_right,
		 ctui_attr_color(palette->green,
				 ctui_tone_background(CTUI_TONE_BAR)));
}

static void draw(void)
{
	bool unicode = ctui_theme_unicode();
	/* The trailing space keeps the cell of the divider. */
	ctui_tabbar bar = {.brand =
			       unicode ? BRAND_UNICODE " " : BRAND_ASCII " "};
	const ctui_segment left[] = {{"pass-gpd", CTUI_TONE_DARK, true}};
	const ctui_segment right[] = {
	    {PASS_GPD_VERSION, CTUI_TONE_DARK, false}};

	erase();
	if (LINES > 0) {
		ctui_tabbar_draw(0, &bar);
		draw_brand(unicode ? BRAND_UNICODE : BRAND_ASCII);
	}
	if (LINES > 1)
		ctui_statusbar_draw(LINES - 1, left, 1, right, 1);
	refresh();
}

static int loop(void)
{
	for (;;) {
		draw();
		int key = getch();
		if (key == ERR)
			return 1;
		if (key == 'q' || key == CTRL_Q)
			return 0;
		if (key == KEY_RESIZE)
			clearok(stdscr, true);
	}
}

int pass_gpd_run(void)
{
	if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO)) {
		fputs("pass-gpd: an interactive terminal is required\n",
		      stderr);
		return 1;
	}
	setlocale(LC_ALL, "");
	SCREEN *screen = newterm(NULL, stdout, stdin);
	if (!screen) {
		fputs("pass-gpd: cannot initialise the terminal\n", stderr);
		return 1;
	}
	bool ready =
	    raw() != ERR && noecho() != ERR && keypad(stdscr, true) != ERR;
	int status = 1;
	if (ready) {
		curs_set(0);
		ctui_theme_init();
		status = loop();
	}
	endwin();
	delscreen(screen);
	if (!ready)
		fputs("pass-gpd: cannot configure the terminal\n", stderr);
	return status;
}
