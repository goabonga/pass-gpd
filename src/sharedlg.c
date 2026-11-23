/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Chris <goabonga@pm.me> */

#include "sharedlg.h"

#include <ctui/frame.h>
#include <ctui/text.h>
#include <ctui/theme.h>
#include <stdio.h>
#include <string.h>

enum { MENU_WIDTH = 44, WIDTH = 76, HEIGHT = 40, PAD = 2, ESC = 27 };

void pass_gpd_sharedlg_open(pass_gpd_sharedlg *d, const char *name,
			    bool has_password, bool has_otp)
{
	memset(d, 0, sizeof(*d));
	d->share.poll_fd = d->share.listen_fd = -1;
	snprintf(d->title, sizeof(d->title), "Share %s", name);
	d->items[0] = (ctui_list_item){"Password", NULL, !has_password};
	d->items[1] = (ctui_list_item){"OTP code", NULL, !has_otp};
	ctui_list_init(&d->menu, d->items, 2, true);
	d->open = true;
}

pass_gpd_share_choice pass_gpd_sharedlg_choice(const pass_gpd_sharedlg *d)
{
	return d->menu.selected == 1 ? PASS_GPD_SHARE_OTP
				     : PASS_GPD_SHARE_PASSWORD;
}

void pass_gpd_sharedlg_close(pass_gpd_sharedlg *d)
{
	if (d->running)
		pass_gpd_share_stop(&d->share);
	pass_gpd_qr_free(&d->qr);
	d->running = false;
	d->open = false;
}

ctui_dialog_result pass_gpd_sharedlg_key(pass_gpd_sharedlg *d, int key)
{
	if (!d->open)
		return CTUI_DIALOG_CANCELLED;
	if (key == ESC) {
		pass_gpd_sharedlg_close(d);
		return CTUI_DIALOG_CANCELLED;
	}
	if (!d->running &&
	    ctui_list_key(&d->menu, key, 1) == CTUI_LIST_ACTIVATED)
		return CTUI_DIALOG_ACCEPTED;
	return CTUI_DIALOG_OPEN;
}

bool pass_gpd_sharedlg_geometry(const pass_gpd_sharedlg *d, int lines, int cols,
				ctui_rect *box)
{
	if (!d->running)
		return ctui_dialog_box(lines, cols, MENU_WIDTH,
				       ctui_menu_height(&d->menu) + 3, box);
	return ctui_dialog_box(lines, cols, WIDTH, HEIGHT, box);
}

bool pass_gpd_sharedlg_close_cell(const pass_gpd_sharedlg *d, int lines,
				  int cols, int *y, int *x)
{
	ctui_rect box;

	if (!pass_gpd_sharedlg_geometry(d, lines, cols, &box))
		return false;
	for (int cx = box.x; cx < box.x + box.width; cx++)
		if (ctui_frame_close_hit(box.y, box.x, box.width, box.y, cx)) {
			*y = box.y;
			*x = cx;
			return true;
		}
	return false;
}

ctui_dialog_result pass_gpd_sharedlg_mouse(pass_gpd_sharedlg *d, int y, int x,
					   mmask_t bstate, int lines, int cols)
{
	ctui_rect box;

	if (!d->open)
		return CTUI_DIALOG_CANCELLED;
	if (!(bstate & (BUTTON1_PRESSED | BUTTON1_CLICKED)) ||
	    !pass_gpd_sharedlg_geometry(d, lines, cols, &box))
		return CTUI_DIALOG_OPEN;
	if (ctui_frame_close_hit(box.y, box.x, box.width, y, x)) {
		pass_gpd_sharedlg_close(d);
		return CTUI_DIALOG_CANCELLED;
	}
	if (d->running || x <= box.x || x >= box.x + box.width - 1)
		return CTUI_DIALOG_OPEN;
	/* The menu starts under the question and a padding row. */
	int row = y - (box.y + 3);
	if (row >= 0 && (size_t)row < d->menu.count &&
	    ctui_list_select(&d->menu, (size_t)row))
		return CTUI_DIALOG_ACCEPTED;
	return CTUI_DIALOG_OPEN;
}

bool pass_gpd_sharedlg_start(pass_gpd_sharedlg *d, const char *address,
			     unsigned ttl, pass_gpd_share_content content,
			     void *data)
{
	d->running = true;
	d->error[0] = '\0';
	if (!pass_gpd_share_start(&d->share, address, 0, ttl, content, data,
				  d->error, sizeof(d->error))) {
		d->state = PASS_GPD_SHARE_FAILED;
		return false;
	}
	d->state = PASS_GPD_SHARE_RUNNING;
	if (!pass_gpd_qr_encode(&d->qr, d->share.url, d->error,
				sizeof(d->error))) {
		pass_gpd_share_stop(&d->share);
		d->state = PASS_GPD_SHARE_FAILED;
		return false;
	}
	return true;
}

int pass_gpd_sharedlg_fd(const pass_gpd_sharedlg *d)
{
	return d->open && d->running ? pass_gpd_share_fd(&d->share) : -1;
}

pass_gpd_share_state pass_gpd_sharedlg_step(pass_gpd_sharedlg *d, time_t now)
{
	if (d->open && d->running && pass_gpd_share_fd(&d->share) >= 0)
		d->state = pass_gpd_share_step(&d->share, now);
	return d->state;
}

static const char *state_text(const pass_gpd_sharedlg *d, time_t now, char *out,
			      size_t cap)
{
	long left = (long)(d->share.deadline - now);

	switch (d->state) {
	case PASS_GPD_SHARE_RUNNING:
		snprintf(out, cap, "Waiting for the phone: %lds left",
			 left > 0 ? left : 0);
		break;
	case PASS_GPD_SHARE_SERVED:
		snprintf(out, cap, "Served: the link no longer works");
		break;
	case PASS_GPD_SHARE_EXPIRED:
		snprintf(out, cap, "Expired: the link no longer works");
		break;
	case PASS_GPD_SHARE_BLOCKED:
		snprintf(out, cap,
			 "Blocked after wrong codes or too many bad requests");
		break;
	case PASS_GPD_SHARE_FAILED:
		snprintf(out, cap, "Failed: %s",
			 d->error[0] ? d->error : "the server stopped");
		break;
	}
	return out;
}

void pass_gpd_sharedlg_draw(pass_gpd_sharedlg *d, pass_gpd_qr_graphics g,
			    time_t now, int lines, int cols)
{
	ctui_rect box;
	char line[320];
	int text = ctui_attr(CTUI_PAIR_DIALOG, false);

	if (!d->open || !pass_gpd_sharedlg_geometry(d, lines, cols, &box))
		return;
	ctui_frame_draw(box.y, box.x, box.height, box.width, true, true,
			d->title);
	ctui_frame_close_draw(box.y, box.x, box.width, true);
	if (!d->running) {
		ctui_put(box.y + 1, box.x + PAD, box.width - 2 * PAD,
			 "What to share?", text);
		ctui_menu_draw(&d->menu, box.y + 2, box.x + 1, box.width - 2);
		return;
	}
	int inner = box.width - 2 * PAD;
	if (d->state == PASS_GPD_SHARE_RUNNING ||
	    d->state == PASS_GPD_SHARE_SERVED ||
	    d->state == PASS_GPD_SHARE_EXPIRED ||
	    d->state == PASS_GPD_SHARE_BLOCKED)
		ctui_put(box.y + 1, box.x + PAD, inner,
			 d->share.url[0] ? d->share.url : "",
			 ctui_attr(CTUI_PAIR_DIALOG, true));
	ctui_put(box.y + 2, box.x + PAD, inner,
		 state_text(d, now, line, sizeof(line)),
		 d->state == PASS_GPD_SHARE_FAILED ||
			 d->state == PASS_GPD_SHARE_BLOCKED
		     ? ctui_attr(CTUI_PAIR_ERROR, true)
		     : text);
	if (d->state == PASS_GPD_SHARE_RUNNING) {
		snprintf(line, sizeof(line), "Code to type on the phone: %s",
			 d->share.code);
		ctui_put(box.y + 3, box.x + PAD, inner, line,
			 ctui_attr(CTUI_PAIR_DIALOG, true));
		pass_gpd_qr_draw(&d->qr, g, box.y + 5, box.x + PAD,
				 box.height - 6, inner);
	}
}
