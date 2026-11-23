/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Chris <goabonga@pm.me> */

#include "otpdlg.h"
#include "otp.h"

#include <ctui/frame.h>
#include <ctui/text.h>
#include <ctui/theme.h>
#include <stdio.h>
#include <string.h>

enum { WIDTH = 100, HEIGHT = 9, PAD = 2 };

void pass_gpd_otpdlg_open(pass_gpd_otpdlg *d, const char *title,
			  const char *label, char *buffer, size_t cap)
{
	memset(d, 0, sizeof(*d));
	snprintf(d->title, sizeof(d->title), "%s", title);
	snprintf(d->label, sizeof(d->label), "%s", label);
	if (cap)
		explicit_bzero(buffer, cap);
	ctui_input_init(&d->input, buffer, cap);
	d->open = true;
}

void pass_gpd_otpdlg_cancel(pass_gpd_otpdlg *d)
{
	if (d->input.text && d->input.capacity)
		explicit_bzero(d->input.text, d->input.capacity);
	explicit_bzero(d->input.pending, sizeof(d->input.pending));
	d->input.pending_len = 0;
	d->error[0] = '\0';
	d->open = false;
}

/* Removes the spaces around the text of the input. */
static void trim(ctui_input *in)
{
	char *s = in->text;
	size_t n = strlen(s), start = 0;

	while (n && (s[n - 1] == ' ' || s[n - 1] == '\t'))
		s[--n] = '\0';
	while (start < n && (s[start] == ' ' || s[start] == '\t'))
		start++;
	memmove(s, s + start, n - start + 1);
	explicit_bzero(s + n - start + 1, start);
	in->cursor = n - start;
	in->scroll = 0;
}

/* Whether the URI typed is valid; its reason in d->error when not. */
static bool valid(pass_gpd_otpdlg *d)
{
	pass_gpd_otp otp;

	trim(&d->input);
	bool ok =
	    pass_gpd_otp_parse(&otp, d->input.text, d->error, sizeof(d->error));
	pass_gpd_otp_wipe(&otp);
	if (ok)
		d->error[0] = '\0';
	return ok;
}

ctui_dialog_result pass_gpd_otpdlg_key(pass_gpd_otpdlg *d, int key)
{
	if (!d->open)
		return CTUI_DIALOG_CANCELLED;
	switch (ctui_input_key(&d->input, key)) {
	case CTUI_INPUT_SUBMITTED:
		if (!valid(d))
			return CTUI_DIALOG_OPEN;
		d->open = false;
		return CTUI_DIALOG_ACCEPTED;
	case CTUI_INPUT_CANCELLED:
		pass_gpd_otpdlg_cancel(d);
		return CTUI_DIALOG_CANCELLED;
	default:
		return CTUI_DIALOG_OPEN;
	}
}

bool pass_gpd_otpdlg_geometry(int lines, int cols, ctui_rect *box)
{
	return ctui_dialog_box(lines, cols, WIDTH, HEIGHT, box);
}

bool pass_gpd_otpdlg_close_cell(int lines, int cols, int *y, int *x)
{
	ctui_rect box;

	if (!pass_gpd_otpdlg_geometry(lines, cols, &box))
		return false;
	for (int cx = box.x; cx < box.x + box.width; cx++)
		if (ctui_frame_close_hit(box.y, box.x, box.width, box.y, cx)) {
			*y = box.y;
			*x = cx;
			return true;
		}
	return false;
}

/* The row of the input inside the box. */
static int input_row(const ctui_rect *box)
{
	return box->y + 3;
}

ctui_dialog_result pass_gpd_otpdlg_mouse(pass_gpd_otpdlg *d, int y, int x,
					 mmask_t bstate, int lines, int cols)
{
	ctui_rect box;

	if (!d->open)
		return CTUI_DIALOG_CANCELLED;
	if (!(bstate & (BUTTON1_PRESSED | BUTTON1_CLICKED)) ||
	    !pass_gpd_otpdlg_geometry(lines, cols, &box))
		return CTUI_DIALOG_OPEN;
	if (ctui_frame_close_hit(box.y, box.x, box.width, y, x)) {
		pass_gpd_otpdlg_cancel(d);
		return CTUI_DIALOG_CANCELLED;
	}
	if (y == input_row(&box) && x >= box.x + PAD &&
	    x < box.x + box.width - PAD)
		ctui_input_click(&d->input, box.width - 2 * PAD,
				 x - box.x - PAD);
	return CTUI_DIALOG_OPEN;
}

void pass_gpd_otpdlg_draw(pass_gpd_otpdlg *d, int lines, int cols)
{
	ctui_rect box;
	int inner, text = ctui_attr(CTUI_PAIR_DIALOG, false);

	if (!d->open || !pass_gpd_otpdlg_geometry(lines, cols, &box))
		return;
	inner = box.width - 2 * PAD;
	ctui_frame_draw(box.y, box.x, box.height, box.width, true, true,
			d->title);
	ctui_frame_close_draw(box.y, box.x, box.width, true);
	ctui_put(box.y + 1, box.x + PAD, inner, d->label, text);
	ctui_input_draw(&d->input, input_row(&box), box.x + PAD, inner, true);
	if (d->error[0])
		ctui_put(box.y + 5, box.x + PAD, inner, d->error,
			 ctui_attr(CTUI_PAIR_ERROR, true));
	ctui_put(box.y + 6, box.x + PAD, inner,
		 "Enter adds the URI, Esc cancels", text);
}
