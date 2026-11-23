/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Chris <goabonga@pm.me> */

#include "editdlg.h"

#include <ctui/frame.h>
#include <ctui/text.h>
#include <ctui/theme.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { WIDTH = 100, HEIGHT = 30, PAD = 2, ESC = 27 };

bool pass_gpd_editdlg_open(pass_gpd_editdlg *d, const char *title,
			   const char *text, size_t len)
{
	char *copy = malloc(len + 1);
	bool ok;

	memset(d, 0, sizeof(*d));
	if (!copy)
		return false;
	memcpy(copy, text, len);
	copy[len] = '\0';
	ok = ctui_textarea_init(&d->area, copy);
	explicit_bzero(copy, len + 1);
	free(copy);
	if (!ok)
		return false;
	snprintf(d->title, sizeof(d->title), "%s", title);
	d->open = true;
	return true;
}

static void wipe(char *p, size_t n)
{
	if (p && n)
		explicit_bzero(p, n);
}

void pass_gpd_editdlg_close(pass_gpd_editdlg *d)
{
	if (!d->open)
		return;
	/* The text and its history hold the secret: wipe them first. */
	wipe(d->area.text, d->area.cap);
	wipe(d->area.clip, d->area.clip_len);
	for (size_t i = 0; i < d->area.undo_len; i++) {
		wipe(d->area.undo[i].removed, d->area.undo[i].removed_len);
		wipe(d->area.undo[i].added, d->area.undo[i].added_len);
	}
	for (size_t i = 0; i < d->area.redo_len; i++) {
		wipe(d->area.redo[i].removed, d->area.redo[i].removed_len);
		wipe(d->area.redo[i].added, d->area.redo[i].added_len);
	}
	ctui_textarea_free(&d->area);
	d->open = false;
}

const char *pass_gpd_editdlg_text(const pass_gpd_editdlg *d, size_t *len)
{
	*len = ctui_textarea_length(&d->area);
	return ctui_textarea_text(&d->area);
}

bool pass_gpd_editdlg_geometry(int lines, int cols, ctui_rect *box)
{
	return ctui_dialog_box(lines, cols, WIDTH, HEIGHT, box);
}

bool pass_gpd_editdlg_close_cell(int lines, int cols, int *y, int *x)
{
	ctui_rect box;

	if (!pass_gpd_editdlg_geometry(lines, cols, &box))
		return false;
	for (int cx = box.x; cx < box.x + box.width; cx++)
		if (ctui_frame_close_hit(box.y, box.x, box.width, box.y, cx)) {
			*y = box.y;
			*x = cx;
			return true;
		}
	return false;
}

/* The text area inside the box: below the frame, above the hint row. */
static void area(const ctui_rect *box, ctui_rect *text)
{
	text->y = box->y + 1;
	text->x = box->x + PAD;
	text->width = box->width - 2 * PAD;
	text->height = box->height - 3;
}

ctui_dialog_result pass_gpd_editdlg_key(pass_gpd_editdlg *d, int key, int lines,
					int cols)
{
	ctui_rect box, text;

	if (!d->open)
		return CTUI_DIALOG_CANCELLED;
	if (key == ESC) {
		pass_gpd_editdlg_close(d);
		return CTUI_DIALOG_CANCELLED;
	}
	size_t rows = 10;
	if (pass_gpd_editdlg_geometry(lines, cols, &box)) {
		area(&box, &text);
		rows = text.height > 0 ? (size_t)text.height : 1;
	}
	ctui_textarea_key(&d->area, key, rows);
	return CTUI_DIALOG_OPEN;
}

ctui_dialog_result pass_gpd_editdlg_mouse(pass_gpd_editdlg *d, int y, int x,
					  mmask_t bstate, int lines, int cols)
{
	ctui_rect box, text;

	if (!d->open)
		return CTUI_DIALOG_CANCELLED;
	if (!pass_gpd_editdlg_geometry(lines, cols, &box))
		return CTUI_DIALOG_OPEN;
	area(&box, &text);
	if (bstate & (BUTTON1_PRESSED | BUTTON1_CLICKED)) {
		if (ctui_frame_close_hit(box.y, box.x, box.width, y, x)) {
			pass_gpd_editdlg_close(d);
			return CTUI_DIALOG_CANCELLED;
		}
		ctui_textarea_press(&d->area, text.width, text.height,
				    y - text.y, x - text.x);
	} else if (bstate & BUTTON1_RELEASED) {
		ctui_textarea_release(&d->area);
	} else if (bstate & REPORT_MOUSE_POSITION) {
		if (d->area.dragging)
			ctui_textarea_drag(&d->area, text.width, text.height,
					   y - text.y, x - text.x);
	} else if (bstate & BUTTON4_PRESSED) {
		ctui_textarea_key(&d->area, KEY_UP, 1);
	} else if (bstate & BUTTON5_PRESSED) {
		ctui_textarea_key(&d->area, KEY_DOWN, 1);
	}
	return CTUI_DIALOG_OPEN;
}

void pass_gpd_editdlg_draw(pass_gpd_editdlg *d, const char *hint, int lines,
			   int cols)
{
	ctui_rect box, text;

	if (!d->open || !pass_gpd_editdlg_geometry(lines, cols, &box))
		return;
	ctui_frame_draw(box.y, box.x, box.height, box.width, true, true,
			d->title);
	ctui_frame_close_draw(box.y, box.x, box.width, true);
	area(&box, &text);
	if (text.height > 0 && text.width > 0)
		ctui_textarea_draw(&d->area, text.y, text.x, text.width,
				   text.height, true);
	if (hint)
		ctui_put(box.y + box.height - 2, box.x + PAD,
			 box.width - 2 * PAD, hint,
			 ctui_attr(CTUI_PAIR_DIALOG, false));
}
