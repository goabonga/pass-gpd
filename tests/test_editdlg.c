/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Chris <goabonga@pm.me> */

/*
 * Unit tests of the dialog editing an entry. `test_editdlg --close LINES
 * COLS` prints the cell "y x" of its close button, for the
 * pseudo-terminal tests.
 */

#include "editdlg.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

#define CHECK(cond)                                                            \
	do {                                                                   \
		if (!(cond)) {                                                 \
			fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, \
				__LINE__, #cond);                              \
			failures++;                                            \
		}                                                              \
	} while (0)

enum { LINES_ = 24, COLS_ = 80, ESC = 27 };

static bool text_is(const pass_gpd_editdlg *d, const char *want)
{
	size_t len;
	const char *text = pass_gpd_editdlg_text(d, &len);

	return len == strlen(want) && memcmp(text, want, len) == 0;
}

static void test_edit(void)
{
	pass_gpd_editdlg d;

	CHECK(pass_gpd_editdlg_open(&d, "Edit web/site", "pw\nlogin: me", 12));
	CHECK(d.open);
	CHECK(strcmp(d.title, "Edit web/site") == 0);
	CHECK(text_is(&d, "pw\nlogin: me"));
	CHECK(!d.area.modified);
	CHECK(pass_gpd_editdlg_key(&d, KEY_DOWN, LINES_, COLS_) ==
	      CTUI_DIALOG_OPEN);
	CHECK(pass_gpd_editdlg_key(&d, KEY_END, LINES_, COLS_) ==
	      CTUI_DIALOG_OPEN);
	CHECK(pass_gpd_editdlg_key(&d, '!', LINES_, COLS_) == CTUI_DIALOG_OPEN);
	CHECK(text_is(&d, "pw\nlogin: me!"));
	CHECK(d.area.modified);
	pass_gpd_editdlg_close(&d);
	CHECK(!d.open);
	pass_gpd_editdlg_close(&d); /* twice is harmless */
}

static void test_escape_cancels(void)
{
	pass_gpd_editdlg d;

	CHECK(pass_gpd_editdlg_open(&d, "Edit", "pw", 2));
	CHECK(pass_gpd_editdlg_key(&d, ESC, LINES_, COLS_) ==
	      CTUI_DIALOG_CANCELLED);
	CHECK(!d.open);
	CHECK(pass_gpd_editdlg_key(&d, 'x', LINES_, COLS_) ==
	      CTUI_DIALOG_CANCELLED);
}

static void test_close_button(void)
{
	pass_gpd_editdlg d;
	ctui_rect box;
	int y, x;

	CHECK(pass_gpd_editdlg_geometry(LINES_, COLS_, &box));
	CHECK(pass_gpd_editdlg_close_cell(LINES_, COLS_, &y, &x));
	CHECK(y == box.y && x > box.x && x < box.x + box.width);
	CHECK(pass_gpd_editdlg_open(&d, "Edit", "pw\nsecond", 9));
	/* A click in the text moves the cursor; the dialog stays. */
	CHECK(pass_gpd_editdlg_mouse(&d, box.y + 2, box.x + 3, BUTTON1_PRESSED,
				     LINES_, COLS_) == CTUI_DIALOG_OPEN);
	CHECK(pass_gpd_editdlg_mouse(&d, box.y + 2, box.x + 3, BUTTON1_RELEASED,
				     LINES_, COLS_) == CTUI_DIALOG_OPEN);
	size_t line, byte;
	ctui_textarea_locate(&d.area, d.area.cursor, &line, &byte);
	CHECK(line == 1 && byte == 1);
	CHECK(pass_gpd_editdlg_mouse(&d, y, x, BUTTON5_PRESSED, LINES_,
				     COLS_) == CTUI_DIALOG_OPEN);
	CHECK(pass_gpd_editdlg_mouse(&d, y, x, BUTTON1_PRESSED, LINES_,
				     COLS_) == CTUI_DIALOG_CANCELLED);
	CHECK(!d.open);
}

static void test_small_screen(void)
{
	ctui_rect box;
	int y, x;

	CHECK(!pass_gpd_editdlg_geometry(2, 8, &box));
	CHECK(!pass_gpd_editdlg_close_cell(2, 8, &y, &x));
}

int main(int argc, char **argv)
{
	if (argc == 4 && strcmp(argv[1], "--close") == 0) {
		int y, x;

		if (!pass_gpd_editdlg_close_cell((int)strtol(argv[2], NULL, 10),
						 (int)strtol(argv[3], NULL, 10),
						 &y, &x))
			return 1;
		printf("%d %d\n", y, x);
		return 0;
	}
	test_edit();
	test_escape_cancels();
	test_close_button();
	test_small_screen();
	if (failures) {
		fprintf(stderr, "%d check(s) failed\n", failures);
		return 1;
	}
	puts("all tests passed");
	return 0;
}
