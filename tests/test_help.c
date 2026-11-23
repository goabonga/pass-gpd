/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Chris <goabonga@pm.me> */

/*
 * Unit tests of the shortcuts dialog. `test_help --close LINES COLS` prints
 * the cell "y x" of its close button, for the pseudo-terminal tests.
 */

#include "help.h"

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

/* The cell of the close button of a dialog on a lines x cols screen. */
static bool close_cell(int lines, int cols, int *y, int *x)
{
	pass_gpd_help help;
	ctui_rect box;
	int rows, columns;

	pass_gpd_help_open(&help);
	if (!ctui_helpview_geometry(&help.view, lines, cols, &box, &rows,
				    &columns))
		return false;
	for (int cx = box.x; cx < box.x + box.width; cx++)
		if (ctui_helpview_click(&help.view, lines, cols, box.y, cx) !=
		    CTUI_DIALOG_OPEN) {
			*y = box.y;
			*x = cx;
			return true;
		}
	return false;
}

static void test_open(void)
{
	pass_gpd_help help = {0};

	CHECK(!help.open);
	pass_gpd_help_open(&help);
	CHECK(help.open);
	CHECK(strcmp(help.view.title, "Keyboard shortcuts") == 0);
	CHECK(ctui_helpview_lines(&help.view) > 0);
}

/* The keys listed for description, or NULL. */
static const char *keys_of(const pass_gpd_help *help, const char *description)
{
	for (size_t g = 0; g < help->view.group_count; g++)
		for (size_t i = 0; i < help->view.groups[g].count; i++)
			if (!strcmp(help->view.groups[g].entries[i].description,
				    description))
				return help->view.groups[g].entries[i].keys;
	return NULL;
}

static bool lists(const pass_gpd_help *help, const char *description,
		  const char *keys)
{
	const char *found = keys_of(help, description);

	if (!found || strcmp(found, keys) != 0) {
		fprintf(stderr, "  %s: %s\n", description,
			found ? found : "missing");
		return false;
	}
	return true;
}

static void test_store_shortcuts(void)
{
	pass_gpd_help help;

	pass_gpd_help_open(&help);
	CHECK(lists(&help, "Open the selected entry", "Enter"));
	CHECK(lists(&help, "Filter the entries", "/"));
	CHECK(lists(&help, "Clear the filter", "Esc"));
	CHECK(lists(&help, "Show or hide the password", "r"));
	CHECK(lists(&help, "Back to the entries", "Esc"));
}

static void test_edit_shortcuts(void)
{
	pass_gpd_help help;

	pass_gpd_help_open(&help);
	CHECK(lists(&help, "Add an entry", "a"));
	CHECK(lists(&help, "Edit the selected entry", "e"));
	CHECK(lists(&help, "Rename or move the selected entry", "m"));
	CHECK(lists(&help, "Delete the selected entry", "d"));
	CHECK(lists(&help, "Edit the entry", "e"));
	CHECK(lists(&help, "Rename or move the entry", "m"));
	CHECK(lists(&help, "Delete the entry", "d"));
	CHECK(lists(&help, "Save the entry", "Ctrl+S"));
	CHECK(lists(&help, "Cancel the changes", "Esc"));
}

static void test_otp_shortcuts(void)
{
	pass_gpd_help help;

	pass_gpd_help_open(&help);
	CHECK(lists(&help, "Copy the OTP code of the selected entry", "o"));
	CHECK(lists(&help, "Copy the OTP code", "o"));
	CHECK(lists(&help, "Add an OTP entry, or an OTP secret to an entry",
		    "A"));
	CHECK(lists(&help, "Add or replace the OTP secret of the entry", "A"));
}

static void test_share_shortcuts(void)
{
	pass_gpd_help help;

	pass_gpd_help_open(&help);
	CHECK(lists(&help, "Share the selected entry with a phone", "s"));
	CHECK(lists(&help, "Share the password or the OTP code", "s"));
}

static void test_question_keys(void)
{
	pass_gpd_help help;

	pass_gpd_help_open(&help);
	CHECK(lists(&help, "Answer a question", "y / n"));
}

static void test_clipboard_shortcuts(void)
{
	pass_gpd_config config;
	pass_gpd_help help;

	pass_gpd_help_open(&help);
	CHECK(lists(&help, "Copy the password of the selected entry", "c"));
	CHECK(lists(&help, "Copy the password", "c"));
	pass_gpd_config_default(&config);
	config.bindings[PASS_GPD_ACT_COPY] =
	    (pass_gpd_binding){.keys = {'y'}, .count = 1, .label = "y"};
	pass_gpd_help_bind(&config);
	pass_gpd_help_open(&help);
	CHECK(lists(&help, "Copy the password", "y"));
	pass_gpd_help_bind(NULL);
}

static void test_closing_keys(void)
{
	const int keys[] = {ESC, '\n', 'q', '?', KEY_F(1)};

	for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
		pass_gpd_help help;

		pass_gpd_help_open(&help);
		pass_gpd_help_key(&help, keys[i], LINES_, COLS_);
		CHECK(!help.open);
	}
}

static void test_scrolling_keys_keep_it_open(void)
{
	pass_gpd_help help;

	pass_gpd_help_open(&help);
	pass_gpd_help_key(&help, KEY_DOWN, LINES_, COLS_);
	pass_gpd_help_key(&help, KEY_NPAGE, LINES_, COLS_);
	CHECK(help.open);
}

static void test_close_button(void)
{
	pass_gpd_help help;
	int y, x;

	CHECK(close_cell(LINES_, COLS_, &y, &x));
	pass_gpd_help_open(&help);
	pass_gpd_help_mouse(&help, y, x, BUTTON1_PRESSED, LINES_, COLS_);
	CHECK(!help.open);
}

static void test_other_clicks_and_wheel_keep_it_open(void)
{
	pass_gpd_help help;
	int y, x;

	CHECK(close_cell(LINES_, COLS_, &y, &x));
	pass_gpd_help_open(&help);
	pass_gpd_help_mouse(&help, y + 2, x - 4, BUTTON1_PRESSED, LINES_,
			    COLS_);
	pass_gpd_help_mouse(&help, y, x, BUTTON5_PRESSED, LINES_, COLS_);
	pass_gpd_help_mouse(&help, y, x, BUTTON4_PRESSED, LINES_, COLS_);
	CHECK(help.open);
}

static void test_bound_shortcuts(void)
{
	pass_gpd_config config;
	pass_gpd_help help;

	pass_gpd_config_default(&config);
	config.bindings[PASS_GPD_ACT_HELP] =
	    (pass_gpd_binding){.keys = {'h'}, .count = 1, .label = "h"};
	pass_gpd_help_bind(&config);
	pass_gpd_help_open(&help);
	CHECK(strcmp(help.view.groups[0].entries[0].keys, "h") == 0);
	CHECK(strcmp(help.view.groups[0].entries[2].keys, "q / Ctrl+Q") == 0);
	pass_gpd_help_key(&help, KEY_F(1), LINES_, COLS_);
	CHECK(help.open);
	pass_gpd_help_key(&help, 'h', LINES_, COLS_);
	CHECK(!help.open);
	pass_gpd_help_bind(NULL);
	pass_gpd_help_open(&help);
	CHECK(strcmp(help.view.groups[0].entries[0].keys, "F1 / ?") == 0);
}

static void test_closed_dialog_ignores_events(void)
{
	pass_gpd_help help = {0};

	pass_gpd_help_key(&help, KEY_DOWN, LINES_, COLS_);
	pass_gpd_help_mouse(&help, 0, 0, BUTTON1_PRESSED, LINES_, COLS_);
	CHECK(!help.open);
}

int main(int argc, char **argv)
{
	if (argc == 4 && strcmp(argv[1], "--close") == 0) {
		int y, x;

		if (!close_cell((int)strtol(argv[2], NULL, 10),
				(int)strtol(argv[3], NULL, 10), &y, &x))
			return 1;
		printf("%d %d\n", y, x);
		return 0;
	}
	test_open();
	test_closing_keys();
	test_scrolling_keys_keep_it_open();
	test_close_button();
	test_other_clicks_and_wheel_keep_it_open();
	test_bound_shortcuts();
	test_closed_dialog_ignores_events();
	test_store_shortcuts();
	test_clipboard_shortcuts();
	test_question_keys();
	test_edit_shortcuts();
	test_otp_shortcuts();
	test_share_shortcuts();
	if (failures) {
		fprintf(stderr, "%d check(s) failed\n", failures);
		return 1;
	}
	puts("all tests passed");
	return 0;
}
