/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Chris <goabonga@pm.me> */

#ifndef PASS_GPD_PINENTRY_H
#define PASS_GPD_PINENTRY_H

#include <ctui/dialog.h>
#include <ctui/input.h>
#include <curses.h>
#include <stdbool.h>
#include <stddef.h>

/*
 * A dialog asking a secret in a masked input: the passphrase of a key for
 * the internal pinentry. The typed text goes straight to the caller's
 * buffer (gpg's locked memory).
 */
typedef struct pass_gpd_pinentry {
	const char *title;
	char label[320];   /* what is asked, wrapped on two rows */
	const char *error; /* shown under the input, may be NULL */
	ctui_input input;
	bool open;
} pass_gpd_pinentry;

/*
 * "Passphrase of the key ALICE <mail> (KEYID)" from a gpg uid hint
 * ("KEYID User <mail>"); just "Passphrase" when the hint is empty.
 */
void pass_gpd_pinentry_describe(const char *uid_hint, char *out, size_t cap);

/* Opens the dialog on buffer (cap bytes), emptied first. */
void pass_gpd_pinentry_open(pass_gpd_pinentry *p, const char *title,
			    const char *label, const char *error, char *buffer,
			    size_t cap);

/* Feeds a key: Enter accepts, Esc cancels, the others edit the input. */
ctui_dialog_result pass_gpd_pinentry_key(pass_gpd_pinentry *p, int key);

/* Feeds a mouse event at screen cell (y, x): a left press on the close
 * button cancels, one in the input moves its cursor. */
ctui_dialog_result pass_gpd_pinentry_mouse(pass_gpd_pinentry *p, int y, int x,
					   mmask_t bstate, int lines, int cols);

/* Where the dialog goes on a lines x cols screen; false when too small. */
bool pass_gpd_pinentry_geometry(int lines, int cols, ctui_rect *box);

/* The cell of its close button. */
bool pass_gpd_pinentry_close_cell(int lines, int cols, int *y, int *x);

void pass_gpd_pinentry_draw(pass_gpd_pinentry *p, int lines, int cols);

/* Wipes the buffer and closes the dialog. */
void pass_gpd_pinentry_cancel(pass_gpd_pinentry *p);

#endif /* PASS_GPD_PINENTRY_H */
