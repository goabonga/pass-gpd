/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Chris <goabonga@pm.me> */

/*
 * Unit tests of the share dialog, its server on the loopback interface.
 * `test_sharedlg --close menu|share LINES COLS` prints the cell "y x" of
 * its close button, for the pseudo-terminal tests.
 */

#include "sharedlg.h"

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

static int asked;

static const char *content(void *data)
{
	(void)data;
	asked++;
	return "secret";
}

static void test_menu(void)
{
	pass_gpd_sharedlg d;
	ctui_rect box;

	pass_gpd_sharedlg_open(&d, "web/site", true, true);
	CHECK(d.open && !d.running);
	CHECK(strcmp(d.title, "Share web/site") == 0);
	CHECK(pass_gpd_sharedlg_choice(&d) == PASS_GPD_SHARE_PASSWORD);
	CHECK(pass_gpd_sharedlg_key(&d, KEY_DOWN) == CTUI_DIALOG_OPEN);
	CHECK(pass_gpd_sharedlg_choice(&d) == PASS_GPD_SHARE_OTP);
	CHECK(pass_gpd_sharedlg_key(&d, '\n') == CTUI_DIALOG_ACCEPTED);
	CHECK(pass_gpd_sharedlg_fd(&d) == -1); /* not started yet */
	pass_gpd_sharedlg_close(&d);
	CHECK(!d.open);

	/* Without an OTP line, only the password can be chosen. */
	pass_gpd_sharedlg_open(&d, "web/site", true, false);
	pass_gpd_sharedlg_key(&d, KEY_DOWN);
	CHECK(pass_gpd_sharedlg_choice(&d) == PASS_GPD_SHARE_PASSWORD);
	CHECK(pass_gpd_sharedlg_key(&d, ESC) == CTUI_DIALOG_CANCELLED);
	CHECK(!d.open);
	CHECK(pass_gpd_sharedlg_key(&d, '\n') == CTUI_DIALOG_CANCELLED);

	/* An OTP entry has no password: only its code can be chosen. */
	pass_gpd_sharedlg_open(&d, "otp/site", false, true);
	CHECK(pass_gpd_sharedlg_choice(&d) == PASS_GPD_SHARE_OTP);
	pass_gpd_sharedlg_key(&d, KEY_UP);
	CHECK(pass_gpd_sharedlg_geometry(&d, LINES_, COLS_, &box));
	CHECK(pass_gpd_sharedlg_mouse(&d, box.y + 3, box.x + 4, BUTTON1_PRESSED,
				      LINES_, COLS_) == CTUI_DIALOG_OPEN);
	CHECK(pass_gpd_sharedlg_choice(&d) == PASS_GPD_SHARE_OTP);
	CHECK(pass_gpd_sharedlg_key(&d, '\n') == CTUI_DIALOG_ACCEPTED);
	pass_gpd_sharedlg_close(&d);
}

static void test_menu_mouse(void)
{
	pass_gpd_sharedlg d;
	ctui_rect box;
	int y, x;

	pass_gpd_sharedlg_open(&d, "web/site", true, true);
	CHECK(pass_gpd_sharedlg_geometry(&d, LINES_, COLS_, &box));
	/* The second item, under the question and a padding row. */
	CHECK(pass_gpd_sharedlg_mouse(&d, box.y + 4, box.x + 4, BUTTON1_PRESSED,
				      LINES_, COLS_) == CTUI_DIALOG_ACCEPTED);
	CHECK(pass_gpd_sharedlg_choice(&d) == PASS_GPD_SHARE_OTP);
	CHECK(pass_gpd_sharedlg_mouse(&d, box.y + 1, box.x + 4, BUTTON1_PRESSED,
				      LINES_, COLS_) == CTUI_DIALOG_OPEN);
	CHECK(pass_gpd_sharedlg_close_cell(&d, LINES_, COLS_, &y, &x));
	CHECK(pass_gpd_sharedlg_mouse(&d, y, x, BUTTON4_PRESSED, LINES_,
				      COLS_) == CTUI_DIALOG_OPEN);
	CHECK(pass_gpd_sharedlg_mouse(&d, y, x, BUTTON1_PRESSED, LINES_,
				      COLS_) == CTUI_DIALOG_CANCELLED);
	CHECK(!d.open);
}

static void test_running(void)
{
	pass_gpd_sharedlg d;
	int y, x, menu_y, menu_x;

	pass_gpd_sharedlg_open(&d, "web/site", true, false);
	CHECK(
	    pass_gpd_sharedlg_close_cell(&d, LINES_, COLS_, &menu_y, &menu_x));
	CHECK(pass_gpd_sharedlg_start(&d, "127.0.0.1", 60, content, NULL));
	CHECK(d.running && d.state == PASS_GPD_SHARE_RUNNING);
	CHECK(strncmp(d.share.url, "http://127.0.0.1:", 17) == 0);
	CHECK(strlen(d.share.code) == PASS_GPD_SHARE_CODE_LEN);
	CHECK(d.qr.size > 0);
	CHECK(pass_gpd_sharedlg_fd(&d) >= 0);
	CHECK(pass_gpd_sharedlg_step(&d, time(NULL)) == PASS_GPD_SHARE_RUNNING);
	/* Keys other than Esc do nothing once it runs. */
	CHECK(pass_gpd_sharedlg_key(&d, '\n') == CTUI_DIALOG_OPEN);
	/* The time to live ends it. */
	CHECK(pass_gpd_sharedlg_step(&d, time(NULL) + 61) ==
	      PASS_GPD_SHARE_EXPIRED);
	CHECK(asked == 0);
	/* The dialog is larger now; its close button stops the server. */
	CHECK(pass_gpd_sharedlg_close_cell(&d, LINES_, COLS_, &y, &x));
	CHECK(y != menu_y || x != menu_x);
	CHECK(pass_gpd_sharedlg_mouse(&d, y, x, BUTTON1_PRESSED, LINES_,
				      COLS_) == CTUI_DIALOG_CANCELLED);
	CHECK(!d.open && pass_gpd_sharedlg_fd(&d) == -1);
	CHECK(d.qr.modules == NULL);
}

static void test_failure(void)
{
	pass_gpd_sharedlg d;

	pass_gpd_sharedlg_open(&d, "web/site", true, false);
	CHECK(
	    !pass_gpd_sharedlg_start(&d, "not an address", 60, content, NULL));
	CHECK(d.running && d.state == PASS_GPD_SHARE_FAILED);
	CHECK(strstr(d.error, "not an address") != NULL);
	CHECK(pass_gpd_sharedlg_fd(&d) == -1);
	CHECK(pass_gpd_sharedlg_key(&d, ESC) == CTUI_DIALOG_CANCELLED);
}

int main(int argc, char **argv)
{
	if (argc == 5 && strcmp(argv[1], "--close") == 0) {
		pass_gpd_sharedlg d;
		int y, x;

		pass_gpd_sharedlg_open(&d, "x", true, false);
		d.running = strcmp(argv[2], "share") == 0;
		if (!pass_gpd_sharedlg_close_cell(
			&d, (int)strtol(argv[3], NULL, 10),
			(int)strtol(argv[4], NULL, 10), &y, &x))
			return 1;
		printf("%d %d\n", y, x);
		return 0;
	}
	test_menu();
	test_menu_mouse();
	test_running();
	test_failure();
	if (failures) {
		fprintf(stderr, "%d check(s) failed\n", failures);
		return 1;
	}
	puts("all tests passed");
	return 0;
}
