/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Chris <goabonga@pm.me> */

#ifndef PASS_GPD_EDITDLG_H
#define PASS_GPD_EDITDLG_H

#include <ctui/dialog.h>
#include <ctui/textarea.h>
#include <curses.h>
#include <stdbool.h>
#include <stddef.h>

/* A dialog editing the whole text of an entry. */
typedef struct pass_gpd_editdlg {
	char title[320];
	ctui_textarea area;
	bool open;
} pass_gpd_editdlg;

/* Opens the dialog on a copy of len bytes of text; false when out of
 * memory. */
bool pass_gpd_editdlg_open(pass_gpd_editdlg *d, const char *title,
			   const char *text, size_t len);

/* Wipes the text and closes the dialog. */
void pass_gpd_editdlg_close(pass_gpd_editdlg *d);

/* The edited text (NUL-terminated) and its length. */
const char *pass_gpd_editdlg_text(const pass_gpd_editdlg *d, size_t *len);

/* Feeds a key: Esc cancels (the dialog closes), the others edit. */
ctui_dialog_result pass_gpd_editdlg_key(pass_gpd_editdlg *d, int key, int lines,
					int cols);

/* A mouse event at screen cell (y, x): the close button cancels, a press
 * or a drag in the text places the cursor or selects. */
ctui_dialog_result pass_gpd_editdlg_mouse(pass_gpd_editdlg *d, int y, int x,
					  mmask_t bstate, int lines, int cols);

bool pass_gpd_editdlg_geometry(int lines, int cols, ctui_rect *box);
bool pass_gpd_editdlg_close_cell(int lines, int cols, int *y, int *x);
void pass_gpd_editdlg_draw(pass_gpd_editdlg *d, const char *hint, int lines,
			   int cols);

#endif /* PASS_GPD_EDITDLG_H */
