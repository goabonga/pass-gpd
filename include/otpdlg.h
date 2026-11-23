/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Chris <goabonga@pm.me> */

#ifndef PASS_GPD_OTPDLG_H
#define PASS_GPD_OTPDLG_H

#include <ctui/dialog.h>
#include <ctui/input.h>
#include <curses.h>
#include <stdbool.h>
#include <stddef.h>

/*
 * The dialog asking the otpauth:// URI of an OTP secret, in a visible
 * input: the URI is checked when it is given, and the reason it is
 * invalid is shown in the dialog. The typed text goes straight to the
 * caller's buffer (locked memory).
 */
typedef struct pass_gpd_otpdlg {
	char title[320];
	char label[320]; /* what is asked */
	char error[256]; /* why the URI is invalid, empty when it is not */
	ctui_input input;
	bool open;
} pass_gpd_otpdlg;

/* Opens the dialog on buffer (cap bytes), emptied first. */
void pass_gpd_otpdlg_open(pass_gpd_otpdlg *d, const char *title,
			  const char *label, char *buffer, size_t cap);

/*
 * Feeds a key: Enter trims the spaces around the URI and accepts it when
 * pass_gpd_otp_parse() does, or else keeps the dialog open with its
 * reason; Esc cancels and wipes the buffer; the others edit the input.
 */
ctui_dialog_result pass_gpd_otpdlg_key(pass_gpd_otpdlg *d, int key);

/* A mouse event at screen cell (y, x): a left press on the close button
 * cancels, one in the input moves its cursor. */
ctui_dialog_result pass_gpd_otpdlg_mouse(pass_gpd_otpdlg *d, int y, int x,
					 mmask_t bstate, int lines, int cols);

/* Wipes the buffer and closes the dialog. */
void pass_gpd_otpdlg_cancel(pass_gpd_otpdlg *d);

bool pass_gpd_otpdlg_geometry(int lines, int cols, ctui_rect *box);
bool pass_gpd_otpdlg_close_cell(int lines, int cols, int *y, int *x);
void pass_gpd_otpdlg_draw(pass_gpd_otpdlg *d, int lines, int cols);

#endif /* PASS_GPD_OTPDLG_H */
