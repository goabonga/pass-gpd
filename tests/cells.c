/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Chris <goabonga@pm.me> */

/*
 * Prints the cell "y x" of the close button of a dialog, for the
 * pseudo-terminal tests:
 *   cells confirm QUESTION NAME LINES COLS
 *   cells prompt LABEL LINES COLS
 */

#include <ctui/dialog.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int number(const char *s)
{
	return (int)strtol(s, NULL, 10);
}

static int confirm(char **argv)
{
	ctui_confirm c;
	ctui_rect box;
	int lines = number(argv[2]), cols = number(argv[3]);

	ctui_confirm_init(&c, argv[0], argv[1]);
	if (!ctui_confirm_geometry(&c, lines, cols, &box))
		return 1;
	for (int y = box.y; y < box.y + box.height; y++)
		for (int x = box.x; x < box.x + box.width; x++)
			if (ctui_confirm_hit(&c, lines, cols, y, x) == 2) {
				printf("%d %d\n", y, x);
				return 0;
			}
	return 1;
}

static int prompt(char **argv)
{
	ctui_prompt p;
	ctui_rect box;
	char value[8] = "";
	int lines = number(argv[1]), cols = number(argv[2]);

	ctui_prompt_init(&p, argv[0], value, sizeof(value));
	if (!ctui_prompt_geometry(&p, lines, cols, &box))
		return 1;
	for (int y = box.y; y < box.y + box.height; y++)
		for (int x = box.x; x < box.x + box.width; x++)
			if (ctui_prompt_close_hit(&p, lines, cols, y, x)) {
				printf("%d %d\n", y, x);
				return 0;
			}
	return 1;
}

int main(int argc, char **argv)
{
	if (argc == 6 && strcmp(argv[1], "confirm") == 0)
		return confirm(argv + 2);
	if (argc == 5 && strcmp(argv[1], "prompt") == 0)
		return prompt(argv + 2);
	fputs("usage: cells confirm QUESTION NAME LINES COLS | "
	      "cells prompt LABEL LINES COLS\n",
	      stderr);
	return 2;
}
