/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Chris <goabonga@pm.me> */

#include "pinentry.h"

#include <ctui/frame.h>
#include <ctui/text.h>
#include <ctui/theme.h>
#include <stdio.h>
#include <string.h>

enum { WIDTH = 64, HEIGHT = 8, PAD = 2 };

void pass_gpd_pinentry_describe(const char *uid_hint, char *out, size_t cap)
{
	size_t id = strcspn(uid_hint, " ");
	const char *user = uid_hint + id;

	while (*user == ' ')
		user++;
	if (!id)
		snprintf(out, cap, "Passphrase");
	else if (!*user)
		snprintf(out, cap, "Passphrase of the key %.*s", (int)id,
			 uid_hint);
	else
		snprintf(out, cap, "Passphrase of the key of %s (%.*s)", user,
			 (int)id, uid_hint);
}

void pass_gpd_pinentry_open(pass_gpd_pinentry *p, const char *title,
			    const char *label, const char *error, char *buffer,
			    size_t cap)
{
	memset(p, 0, sizeof(*p));
	p->title = title;
	snprintf(p->label, sizeof(p->label), "%s", label);
	p->error = error;
	if (cap)
		explicit_bzero(buffer, cap);
	ctui_input_init(&p->input, buffer, cap);
	p->input.mask = true;
	p->open = true;
}

void pass_gpd_pinentry_cancel(pass_gpd_pinentry *p)
{
	if (p->input.text && p->input.capacity)
		explicit_bzero(p->input.text, p->input.capacity);
	explicit_bzero(p->input.pending, sizeof(p->input.pending));
	p->input.pending_len = 0;
	p->open = false;
}

ctui_dialog_result pass_gpd_pinentry_key(pass_gpd_pinentry *p, int key)
{
	if (!p->open)
		return CTUI_DIALOG_CANCELLED;
	switch (ctui_input_key(&p->input, key)) {
	case CTUI_INPUT_SUBMITTED:
		p->open = false;
		return CTUI_DIALOG_ACCEPTED;
	case CTUI_INPUT_CANCELLED:
		pass_gpd_pinentry_cancel(p);
		return CTUI_DIALOG_CANCELLED;
	default:
		return CTUI_DIALOG_OPEN;
	}
}

bool pass_gpd_pinentry_geometry(int lines, int cols, ctui_rect *box)
{
	return ctui_dialog_box(lines, cols, WIDTH, HEIGHT, box);
}

bool pass_gpd_pinentry_close_cell(int lines, int cols, int *y, int *x)
{
	ctui_rect box;

	if (!pass_gpd_pinentry_geometry(lines, cols, &box))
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
	return box->y + 4;
}

ctui_dialog_result pass_gpd_pinentry_mouse(pass_gpd_pinentry *p, int y, int x,
					   mmask_t bstate, int lines, int cols)
{
	ctui_rect box;

	if (!p->open)
		return CTUI_DIALOG_CANCELLED;
	if (!(bstate & (BUTTON1_PRESSED | BUTTON1_CLICKED)) ||
	    !pass_gpd_pinentry_geometry(lines, cols, &box))
		return CTUI_DIALOG_OPEN;
	if (ctui_frame_close_hit(box.y, box.x, box.width, y, x)) {
		pass_gpd_pinentry_cancel(p);
		return CTUI_DIALOG_CANCELLED;
	}
	if (y == input_row(&box) && x >= box.x + PAD &&
	    x < box.x + box.width - PAD)
		ctui_input_click(&p->input, box.width - 2 * PAD,
				 x - box.x - PAD);
	return CTUI_DIALOG_OPEN;
}

/* Draws label wrapped at a space on up to two rows of width cells. */
static void draw_label(const char *label, int y, int x, int width, int attr)
{
	size_t len = strlen(label), cut = len;

	if (width <= 0)
		return;
	if (len > (size_t)width) {
		cut = (size_t)width;
		while (cut > 0 && label[cut] != ' ')
			cut--;
		if (cut == 0)
			cut = (size_t)width;
	}
	char first[CTUI_TEXT_MAX];
	snprintf(first, sizeof(first), "%.*s", (int)cut, label);
	ctui_put(y, x, width, first, attr);
	if (cut < len)
		ctui_put(y + 1, x, width, label + cut + (label[cut] == ' '),
			 attr);
}

void pass_gpd_pinentry_draw(pass_gpd_pinentry *p, int lines, int cols)
{
	ctui_rect box;

	if (!p->open || !pass_gpd_pinentry_geometry(lines, cols, &box))
		return;
	ctui_frame_draw(box.y, box.x, box.height, box.width, true, true,
			p->title);
	ctui_frame_close_draw(box.y, box.x, box.width, true);
	draw_label(p->label, box.y + 1, box.x + PAD, box.width - 2 * PAD,
		   ctui_attr(CTUI_PAIR_DIALOG, false));
	ctui_input_draw(&p->input, input_row(&box), box.x + PAD,
			box.width - 2 * PAD, true);
	if (p->error)
		ctui_put(box.y + 6, box.x + PAD, box.width - 2 * PAD, p->error,
			 ctui_attr(CTUI_PAIR_ERROR, true));
}
