/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Chris <goabonga@pm.me> */

#ifndef PASS_GPD_SHAREDLG_H
#define PASS_GPD_SHAREDLG_H

#include "qr.h"
#include "share.h"

#include <ctui/dialog.h>
#include <ctui/list.h>
#include <curses.h>
#include <stdbool.h>
#include <stddef.h>
#include <time.h>

typedef enum pass_gpd_share_choice {
	PASS_GPD_SHARE_PASSWORD,
	PASS_GPD_SHARE_OTP,
} pass_gpd_share_choice;

/*
 * The dialog sharing a secret of an entry with a phone: a menu of what to
 * share, then the URL of the one-shot server, its QR code, the one-time
 * code that its page asks, the seconds left and what happened. Closing it
 * stops the server.
 */
typedef struct pass_gpd_sharedlg {
	bool open;
	bool running; /* past the menu: the server was started */
	char title[320];
	ctui_list_item items[2];
	ctui_list menu;
	pass_gpd_share share;
	pass_gpd_share_state state;
	pass_gpd_qr qr;
	char error[256]; /* why the server did not start */
} pass_gpd_sharedlg;

/* Opens the menu for the entry name; the password is offered with
 * has_password, the OTP code with has_otp. */
void pass_gpd_sharedlg_open(pass_gpd_sharedlg *d, const char *name,
			    bool has_password, bool has_otp);

/* What the menu chose. */
pass_gpd_share_choice pass_gpd_sharedlg_choice(const pass_gpd_sharedlg *d);

/*
 * Feeds a key: in the menu, Up and Down move and Enter chooses (ACCEPTED:
 * the caller starts the server); Esc closes the dialog (CANCELLED).
 */
ctui_dialog_result pass_gpd_sharedlg_key(pass_gpd_sharedlg *d, int key);

/* A mouse event at screen cell (y, x): the close button closes, a click on
 * an item of the menu chooses it. */
ctui_dialog_result pass_gpd_sharedlg_mouse(pass_gpd_sharedlg *d, int y, int x,
					   mmask_t bstate, int lines, int cols);

/* Starts the server (address NULL: chosen) and makes the QR code of its
 * URL; false with the reason in d->error, shown by the dialog. */
bool pass_gpd_sharedlg_start(pass_gpd_sharedlg *d, const char *address,
			     unsigned ttl, pass_gpd_share_content content,
			     void *data);

/* Serves what is ready and ends the share once its time is over. */
pass_gpd_share_state pass_gpd_sharedlg_step(pass_gpd_sharedlg *d, time_t now);

/* The descriptor to poll while the server runs, or -1. */
int pass_gpd_sharedlg_fd(const pass_gpd_sharedlg *d);

/* Stops the server, wipes the QR code and closes the dialog. */
void pass_gpd_sharedlg_close(pass_gpd_sharedlg *d);

bool pass_gpd_sharedlg_geometry(const pass_gpd_sharedlg *d, int lines, int cols,
				ctui_rect *box);
bool pass_gpd_sharedlg_close_cell(const pass_gpd_sharedlg *d, int lines,
				  int cols, int *y, int *x);

/* Draws the dialog at the time now; a pixel QR code is sent by
 * ctui_image_flush() after refresh(). */
void pass_gpd_sharedlg_draw(pass_gpd_sharedlg *d, pass_gpd_qr_graphics g,
			    time_t now, int lines, int cols);

#endif /* PASS_GPD_SHAREDLG_H */
