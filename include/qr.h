/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Chris <goabonga@pm.me> */

#ifndef PASS_GPD_QR_H
#define PASS_GPD_QR_H

#include <ctui/image.h>
#include <stdbool.h>
#include <stddef.h>

/* Light modules around the symbol, added by every renderer. */
#define PASS_GPD_QR_QUIET 4

/* How a QR code is drawn: the terminal found by ctui (half blocks where it
 * has no pixel graphics), Kitty graphics, Sixel, or text only. */
typedef enum pass_gpd_qr_graphics {
	PASS_GPD_QR_AUTO,
	PASS_GPD_QR_KITTY,
	PASS_GPD_QR_SIXEL,
	PASS_GPD_QR_ASCII
} pass_gpd_qr_graphics;

/* "auto", "kitty", "sixel" or "ascii" into *out; false for any other name. */
bool pass_gpd_qr_graphics_parse(const char *name, pass_gpd_qr_graphics *out);

/* A symbol of size x size modules, row by row, 1 for dark. */
typedef struct pass_gpd_qr {
	int size;
	unsigned char *modules;
} pass_gpd_qr;

/* Encodes text as 8-bit data with the error correction level M, in the
 * smallest version that holds it. False with a message in error when the
 * text is too long or memory runs out; *qr is then empty. */
bool pass_gpd_qr_encode(pass_gpd_qr *qr, const char *text, char *error,
			size_t cap);

/* Whether the module (x, y) is dark; false outside the symbol (the quiet
 * zone). */
bool pass_gpd_qr_dark(const pass_gpd_qr *qr, int x, int y);

/* Wipes and frees the modules (the text may be a secret). */
void pass_gpd_qr_free(pass_gpd_qr *qr);

/* The symbol and its quiet zone as text, one line per row ended by '\n':
 * with unicode, two module rows per line in U+2580, U+2584, U+2588 and
 * spaces (a block is dark); otherwise "##" for a dark module and two spaces
 * for a light one. Writes at most cap bytes, NUL-terminated when cap > 0,
 * and returns the length of the whole text like snprintf(). */
size_t pass_gpd_qr_ascii(const pass_gpd_qr *qr, bool unicode, char *out,
			 size_t cap);

/* The symbol and its quiet zone as an RGB image, black on white, scale
 * pixels per module (1..64). The pixels are malloc()ed: release them with
 * pass_gpd_qr_image_free(). False for an empty symbol, a bad scale or no
 * memory. */
bool pass_gpd_qr_image(const pass_gpd_qr *qr, int scale, ctui_image *img);
void pass_gpd_qr_image_free(ctui_image *img);

/* Draws the symbol centred in the region of cols x rows cells whose top left
 * is (y, x), after ctui_theme_init(). Kitty and Sixel force that protocol;
 * auto uses the one ctui detects and half blocks without; ascii is text
 * (half blocks in a UTF-8 locale, "##" otherwise). Pixel pictures are sent
 * by ctui_image_flush() after refresh(). */
void pass_gpd_qr_draw(const pass_gpd_qr *qr, pass_gpd_qr_graphics g, int y,
		      int x, int rows, int cols);

#endif /* PASS_GPD_QR_H */
