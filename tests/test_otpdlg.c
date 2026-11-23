/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Chris <goabonga@pm.me> */

/*
 * Unit tests of the dialog asking an otpauth:// URI. `test_otpdlg --close
 * LINES COLS` prints the cell "y x" of its close button, for the
 * pseudo-terminal tests.
 */

#include "otpdlg.h"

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

static const char uri[] =
    "otpauth://totp/Example:alice?secret=JBSWY3DPEHPK3PXP";

static void type(pass_gpd_otpdlg *d, const char *text)
{
	for (; *text; text++)
		CHECK(pass_gpd_otpdlg_key(d, (unsigned char)*text) ==
		      CTUI_DIALOG_OPEN);
}

static bool all_zero(const char *buffer, size_t n)
{
	for (size_t i = 0; i < n; i++)
		if (buffer[i])
			return false;
	return true;
}

static void test_accept(void)
{
	pass_gpd_otpdlg d;
	char buffer[256] = "left over";

	pass_gpd_otpdlg_open(&d, "Add an OTP secret", "label", buffer,
			     sizeof(buffer));
	CHECK(d.open && !d.input.mask);
	CHECK(strcmp(d.title, "Add an OTP secret") == 0);
	CHECK(buffer[0] == '\0' && d.error[0] == '\0');
	/* Spaces around a pasted URI are dropped. */
	type(&d, "  ");
	type(&d, uri);
	type(&d, " ");
	CHECK(pass_gpd_otpdlg_key(&d, '\n') == CTUI_DIALOG_ACCEPTED);
	CHECK(!d.open);
	CHECK(strcmp(buffer, uri) == 0);
}

static void test_invalid_stays_open(void)
{
	pass_gpd_otpdlg d;
	char buffer[256];

	pass_gpd_otpdlg_open(&d, "Add an OTP secret", "label", buffer,
			     sizeof(buffer));
	CHECK(pass_gpd_otpdlg_key(&d, '\n') == CTUI_DIALOG_OPEN);
	CHECK(d.open && strcmp(d.error, "not an otpauth:// URI") == 0);
	type(&d, "otpauth://totp/x?issuer=Example");
	CHECK(pass_gpd_otpdlg_key(&d, '\r') == CTUI_DIALOG_OPEN);
	CHECK(d.open && strcmp(d.error, "missing secret") == 0);
	/* Fixed in place: the reason goes once it is valid. */
	type(&d, "&secret=JBSWY3DPEHPK3PXP");
	CHECK(pass_gpd_otpdlg_key(&d, '\n') == CTUI_DIALOG_ACCEPTED);
	CHECK(d.error[0] == '\0');
}

static void test_escape_cancels_and_wipes(void)
{
	pass_gpd_otpdlg d;
	char buffer[256];

	pass_gpd_otpdlg_open(&d, "Add an OTP secret", "label", buffer,
			     sizeof(buffer));
	type(&d, uri);
	CHECK(pass_gpd_otpdlg_key(&d, ESC) == CTUI_DIALOG_CANCELLED);
	CHECK(!d.open);
	CHECK(all_zero(buffer, sizeof(buffer)));
	/* A closed dialog stays closed. */
	CHECK(pass_gpd_otpdlg_key(&d, 'x') == CTUI_DIALOG_CANCELLED);
	CHECK(pass_gpd_otpdlg_mouse(&d, 0, 0, BUTTON1_PRESSED, LINES_, COLS_) ==
	      CTUI_DIALOG_CANCELLED);
}

static void test_close_button(void)
{
	pass_gpd_otpdlg d;
	char buffer[256];
	int y, x;
	ctui_rect box;

	CHECK(pass_gpd_otpdlg_geometry(LINES_, COLS_, &box));
	CHECK(pass_gpd_otpdlg_close_cell(LINES_, COLS_, &y, &x));
	CHECK(y == box.y && x > box.x && x < box.x + box.width);
	pass_gpd_otpdlg_open(&d, "Add an OTP secret", "label", buffer,
			     sizeof(buffer));
	type(&d, "otpauth://");
	/* Elsewhere, the wheel or another button: still open. */
	CHECK(pass_gpd_otpdlg_mouse(&d, y + 1, x - 10, BUTTON1_PRESSED, LINES_,
				    COLS_) == CTUI_DIALOG_OPEN);
	CHECK(pass_gpd_otpdlg_mouse(&d, y, x, BUTTON4_PRESSED, LINES_, COLS_) ==
	      CTUI_DIALOG_OPEN);
	CHECK(pass_gpd_otpdlg_mouse(&d, y, x, BUTTON1_PRESSED, LINES_, COLS_) ==
	      CTUI_DIALOG_CANCELLED);
	CHECK(!d.open);
	CHECK(all_zero(buffer, sizeof(buffer)));
}

static void test_click_in_the_input(void)
{
	pass_gpd_otpdlg d;
	char buffer[256];
	ctui_rect box;

	CHECK(pass_gpd_otpdlg_geometry(LINES_, COLS_, &box));
	pass_gpd_otpdlg_open(&d, "Add an OTP secret", "label", buffer,
			     sizeof(buffer));
	type(&d, "otpauth://");
	CHECK(pass_gpd_otpdlg_mouse(&d, box.y + 3, box.x + 2, BUTTON1_PRESSED,
				    LINES_, COLS_) == CTUI_DIALOG_OPEN);
	CHECK(d.input.cursor == 0);
	type(&d, "X");
	CHECK(strcmp(buffer, "Xotpauth://") == 0);
	pass_gpd_otpdlg_cancel(&d);
	CHECK(all_zero(buffer, sizeof(buffer)));
}

static void test_long_uri(void)
{
	pass_gpd_otpdlg d;
	char buffer[2048], text[400];

	/* Longer than the input is wide: it scrolls, all of it is kept. */
	snprintf(text, sizeof(text), "%s&image=", uri);
	size_t n = strlen(text);
	memset(text + n, 'E', sizeof(text) - n - 1);
	text[sizeof(text) - 1] = '\0';
	pass_gpd_otpdlg_open(&d, "Add an OTP secret", "label", buffer,
			     sizeof(buffer));
	type(&d, text);
	CHECK(pass_gpd_otpdlg_key(&d, '\n') == CTUI_DIALOG_ACCEPTED);
	CHECK(strcmp(buffer, text) == 0);
}

static void test_small_screen(void)
{
	ctui_rect box;
	int y, x;

	CHECK(!pass_gpd_otpdlg_geometry(2, 8, &box));
	CHECK(!pass_gpd_otpdlg_close_cell(2, 8, &y, &x));
}

int main(int argc, char **argv)
{
	if (argc == 4 && strcmp(argv[1], "--close") == 0) {
		int y, x;

		if (!pass_gpd_otpdlg_close_cell((int)strtol(argv[2], NULL, 10),
						(int)strtol(argv[3], NULL, 10),
						&y, &x))
			return 1;
		printf("%d %d\n", y, x);
		return 0;
	}
	test_accept();
	test_invalid_stays_open();
	test_escape_cancels_and_wipes();
	test_close_button();
	test_click_in_the_input();
	test_long_uri();
	test_small_screen();
	if (failures) {
		fprintf(stderr, "%d check(s) failed\n", failures);
		return 1;
	}
	puts("all tests passed");
	return 0;
}
