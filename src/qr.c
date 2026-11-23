/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Chris <goabonga@pm.me> */

#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE /* explicit_bzero() */
#endif

#include "qr.h"

#include <ctui/text.h>
#include <ctui/theme.h>
#include <curses.h>
#include <errno.h>
#include <qrencode.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SCALE_MAX 64

bool pass_gpd_qr_graphics_parse(const char *name, pass_gpd_qr_graphics *out)
{
	static const char *const names[] = {"auto", "kitty", "sixel", "ascii"};

	for (size_t i = 0; name && i < sizeof(names) / sizeof(names[0]); i++)
		if (strcmp(name, names[i]) == 0) {
			*out = (pass_gpd_qr_graphics)i;
			return true;
		}
	return false;
}

bool pass_gpd_qr_encode(pass_gpd_qr *qr, const char *text, char *error,
			size_t cap)
{
	QRcode *code;
	size_t n;

	qr->size = 0;
	qr->modules = NULL;
	errno = 0;
	code = QRcode_encodeString8bit(text, 0, QR_ECLEVEL_M);
	if (!code) {
		snprintf(error, cap, "%s",
			 errno == ERANGE ? "too long for a QR code"
					 : "cannot encode the QR code");
		return false;
	}
	n = (size_t)code->width * (size_t)code->width;
	qr->modules = malloc(n);
	if (!qr->modules) {
		explicit_bzero(code->data, n);
		QRcode_free(code);
		snprintf(error, cap, "%s", "out of memory");
		return false;
	}
	/* bit 0 of each byte is the colour, the others say what it encodes */
	for (size_t i = 0; i < n; i++)
		qr->modules[i] = code->data[i] & 1U;
	qr->size = code->width;
	explicit_bzero(code->data, n);
	QRcode_free(code);
	return true;
}

bool pass_gpd_qr_dark(const pass_gpd_qr *qr, int x, int y)
{
	if (!qr->modules || x < 0 || y < 0 || x >= qr->size || y >= qr->size)
		return false;
	return qr->modules[(size_t)y * (size_t)qr->size + (size_t)x] != 0;
}

void pass_gpd_qr_free(pass_gpd_qr *qr)
{
	if (qr->modules)
		explicit_bzero(qr->modules,
			       (size_t)qr->size * (size_t)qr->size);
	free(qr->modules);
	qr->modules = NULL;
	qr->size = 0;
}

/* Appends s to out while it fits, counting every byte in *len. */
static void put(char *out, size_t cap, size_t *len, const char *s)
{
	for (; *s; s++, (*len)++)
		if (*len + 1 < cap)
			out[*len] = *s;
}

size_t pass_gpd_qr_ascii(const pass_gpd_qr *qr, bool unicode, char *out,
			 size_t cap)
{
	int lo = -PASS_GPD_QR_QUIET, hi = qr->size + PASS_GPD_QR_QUIET;
	size_t len = 0;

	for (int y = lo; qr->modules && y < hi; y += unicode ? 2 : 1) {
		for (int x = lo; x < hi; x++) {
			bool top = pass_gpd_qr_dark(qr, x, y);
			bool bottom = pass_gpd_qr_dark(qr, x, y + 1);

			if (!unicode)
				put(out, cap, &len, top ? "##" : "  ");
			else if (top && bottom)
				put(out, cap, &len, "█");
			else if (top)
				put(out, cap, &len, "▀");
			else if (bottom)
				put(out, cap, &len, "▄");
			else
				put(out, cap, &len, " ");
		}
		put(out, cap, &len, "\n");
	}
	if (cap)
		out[len < cap ? len : cap - 1] = '\0';
	return len;
}

bool pass_gpd_qr_image(const pass_gpd_qr *qr, int scale, ctui_image *img)
{
	int side = qr->size + 2 * PASS_GPD_QR_QUIET;
	unsigned char *px;
	size_t stride;

	memset(img, 0, sizeof(*img));
	if (!qr->modules || qr->size < 1 || scale < 1 || scale > SCALE_MAX)
		return false;
	stride = (size_t)side * (size_t)scale * 3;
	px = malloc(stride * (size_t)side * (size_t)scale);
	if (!px)
		return false;
	for (int py = 0; py < side * scale; py++)
		for (int pxx = 0; pxx < side * scale; pxx++) {
			bool dark = pass_gpd_qr_dark(
			    qr, pxx / scale - PASS_GPD_QR_QUIET,
			    py / scale - PASS_GPD_QR_QUIET);

			memset(px + (size_t)py * stride + (size_t)pxx * 3,
			       dark ? 0 : 255, 3);
		}
	img->pixels = px;
	img->width = img->height = side * scale;
	img->channels = 3;
	img->stride = stride;
	return true;
}

void pass_gpd_qr_image_free(ctui_image *img)
{
	if (img->pixels)
		free((void *)img->pixels);
	memset(img, 0, sizeof(*img));
}

/* The text rendering, centred; dark modules in the terminal's background
 * colour and light ones in its foreground, through reverse video. */
static void draw_text(const pass_gpd_qr *qr, bool unicode, int y, int x,
		      int rows, int cols)
{
	int side = qr->size + 2 * PASS_GPD_QR_QUIET;
	int width = unicode ? side : 2 * side;
	int height = unicode ? (side + 1) / 2 : side;
	int attr =
	    (int)((unsigned)ctui_attr(CTUI_PAIR_BODY, false) | A_REVERSE);
	size_t len = pass_gpd_qr_ascii(qr, unicode, NULL, 0);
	char *text = malloc(len + 1);
	char *line;

	if (!text)
		return;
	pass_gpd_qr_ascii(qr, unicode, text, len + 1);
	if (width < cols)
		x += (cols - width) / 2;
	if (height < rows)
		y += (rows - height) / 2;
	line = text;
	for (int row = 0; row < height && row < rows; row++) {
		char *end = strchr(line, '\n');

		if (!end)
			break;
		*end = '\0';
		ctui_put(y + row, x, cols, line, attr);
		line = end + 1;
	}
	explicit_bzero(text, len + 1);
	free(text);
}

/* Draws through ctui's pixel renderer, with the protocol forced by
 * CTUI_IMAGE_PROTOCOL when force is not NULL (the variable is put back
 * afterwards: the protocol is kept with the picture until it is flushed). */
static void draw_pixels(const pass_gpd_qr *qr, const char *force, int y, int x,
			int rows, int cols)
{
	ctui_image img;
	ctui_image_view view = ctui_image_view_default();
	char *saved = NULL;
	const char *old = getenv("CTUI_IMAGE_PROTOCOL");

	if (!pass_gpd_qr_image(qr, 1, &img))
		return;
	if (force) {
		saved = old ? strdup(old) : NULL;
		setenv("CTUI_IMAGE_PROTOCOL", force, 1);
	}
	view.renderer = CTUI_IMAGE_PIXELS;
	view.scaler = CTUI_IMAGE_NEAREST;
	view.background = (ctui_rgb){255, 255, 255};
	ctui_image_draw(&img, &view, y, x, cols, rows);
	if (force) {
		if (saved)
			setenv("CTUI_IMAGE_PROTOCOL", saved, 1);
		else
			unsetenv("CTUI_IMAGE_PROTOCOL");
		free(saved);
	}
	pass_gpd_qr_image_free(&img);
}

void pass_gpd_qr_draw(const pass_gpd_qr *qr, pass_gpd_qr_graphics g, int y,
		      int x, int rows, int cols)
{
	if (!qr->modules || rows < 1 || cols < 1)
		return;
	switch (g) {
	case PASS_GPD_QR_KITTY:
		draw_pixels(qr, "kitty", y, x, rows, cols);
		break;
	case PASS_GPD_QR_SIXEL:
		draw_pixels(qr, "sixel", y, x, rows, cols);
		break;
	case PASS_GPD_QR_AUTO:
		if (ctui_image_protocol_detect() != CTUI_PROTOCOL_NONE) {
			draw_pixels(qr, NULL, y, x, rows, cols);
			break;
		}
		draw_text(qr, ctui_theme_unicode(), y, x, rows, cols);
		break;
	case PASS_GPD_QR_ASCII:
	default:
		draw_text(qr, ctui_theme_unicode(), y, x, rows, cols);
		break;
	}
}
