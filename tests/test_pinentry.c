/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Chris <goabonga@pm.me> */

/*
 * Unit tests of the passphrase dialog. `test_pinentry --close LINES COLS`
 * prints the cell "y x" of its close button, for the pseudo-terminal
 * tests.
 */

#include "pinentry.h"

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

static void type(pass_gpd_pinentry *p, const char *text)
{
	for (; *text; text++)
		CHECK(pass_gpd_pinentry_key(p, (unsigned char)*text) ==
		      CTUI_DIALOG_OPEN);
}

static bool all_zero(const char *buffer, size_t n)
{
	for (size_t i = 0; i < n; i++)
		if (buffer[i])
			return false;
	return true;
}

static void test_describe(void)
{
	char out[128];

	pass_gpd_pinentry_describe("0123ABCD Alice <a@example.org>", out,
				   sizeof(out));
	CHECK(strcmp(out, "Passphrase of the key of Alice <a@example.org> "
			  "(0123ABCD)") == 0);
	pass_gpd_pinentry_describe("0123ABCD", out, sizeof(out));
	CHECK(strcmp(out, "Passphrase of the key 0123ABCD") == 0);
	pass_gpd_pinentry_describe("", out, sizeof(out));
	CHECK(strcmp(out, "Passphrase") == 0);
}

static void test_accept(void)
{
	pass_gpd_pinentry p;
	char buffer[32] = "left over";

	pass_gpd_pinentry_open(&p, "Passphrase", "label", NULL, buffer,
			       sizeof(buffer));
	CHECK(p.open && p.input.mask);
	CHECK(buffer[0] == '\0');
	type(&p, "secret");
	CHECK(strcmp(buffer, "secret") == 0);
	CHECK(pass_gpd_pinentry_key(&p, KEY_BACKSPACE) == CTUI_DIALOG_OPEN);
	CHECK(pass_gpd_pinentry_key(&p, '\n') == CTUI_DIALOG_ACCEPTED);
	CHECK(!p.open);
	CHECK(strcmp(buffer, "secre") == 0);
}

static void test_escape_cancels_and_wipes(void)
{
	pass_gpd_pinentry p;
	char buffer[32];

	pass_gpd_pinentry_open(&p, "Passphrase", "label",
			       "Wrong passphrase, try again.", buffer,
			       sizeof(buffer));
	CHECK(strcmp(p.error, "Wrong passphrase, try again.") == 0);
	type(&p, "secret");
	CHECK(pass_gpd_pinentry_key(&p, ESC) == CTUI_DIALOG_CANCELLED);
	CHECK(!p.open);
	CHECK(all_zero(buffer, sizeof(buffer)));
	/* A closed dialog stays closed. */
	CHECK(pass_gpd_pinentry_key(&p, 'x') == CTUI_DIALOG_CANCELLED);
}

static void test_close_button(void)
{
	pass_gpd_pinentry p;
	char buffer[32];
	int y, x;
	ctui_rect box;

	CHECK(pass_gpd_pinentry_geometry(LINES_, COLS_, &box));
	CHECK(pass_gpd_pinentry_close_cell(LINES_, COLS_, &y, &x));
	CHECK(y == box.y && x > box.x && x < box.x + box.width);
	pass_gpd_pinentry_open(&p, "Passphrase", "label", NULL, buffer,
			       sizeof(buffer));
	type(&p, "abc");
	/* Elsewhere, the wheel or another button: still open. */
	CHECK(pass_gpd_pinentry_mouse(&p, y + 3, x - 10, BUTTON1_PRESSED,
				      LINES_, COLS_) == CTUI_DIALOG_OPEN);
	CHECK(pass_gpd_pinentry_mouse(&p, y, x, BUTTON4_PRESSED, LINES_,
				      COLS_) == CTUI_DIALOG_OPEN);
	CHECK(pass_gpd_pinentry_mouse(&p, y, x, BUTTON1_PRESSED, LINES_,
				      COLS_) == CTUI_DIALOG_CANCELLED);
	CHECK(!p.open);
	CHECK(all_zero(buffer, sizeof(buffer)));
}

static void test_click_in_the_input(void)
{
	pass_gpd_pinentry p;
	char buffer[32];
	ctui_rect box;

	CHECK(pass_gpd_pinentry_geometry(LINES_, COLS_, &box));
	pass_gpd_pinentry_open(&p, "Passphrase", "label", NULL, buffer,
			       sizeof(buffer));
	type(&p, "abcdef");
	CHECK(pass_gpd_pinentry_mouse(&p, box.y + 4, box.x + 2, BUTTON1_PRESSED,
				      LINES_, COLS_) == CTUI_DIALOG_OPEN);
	CHECK(p.input.cursor == 0);
	type(&p, "X");
	CHECK(strcmp(buffer, "Xabcdef") == 0);
}

static void test_small_screen(void)
{
	ctui_rect box;
	int y, x;

	CHECK(!pass_gpd_pinentry_geometry(2, 8, &box));
	CHECK(!pass_gpd_pinentry_close_cell(2, 8, &y, &x));
}

int main(int argc, char **argv)
{
	if (argc == 4 && strcmp(argv[1], "--close") == 0) {
		int y, x;

		if (!pass_gpd_pinentry_close_cell(
			(int)strtol(argv[2], NULL, 10),
			(int)strtol(argv[3], NULL, 10), &y, &x))
			return 1;
		printf("%d %d\n", y, x);
		return 0;
	}
	test_describe();
	test_accept();
	test_escape_cancels_and_wipes();
	test_close_button();
	test_click_in_the_input();
	test_small_screen();
	if (failures) {
		fprintf(stderr, "%d check(s) failed\n", failures);
		return 1;
	}
	puts("all tests passed");
	return 0;
}
