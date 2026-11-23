/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Chris <goabonga@pm.me> */

#ifndef PASS_GPD_ENTRY_H
#define PASS_GPD_ENTRY_H

#include "gpg.h"
#include "store.h"

#include <stdbool.h>
#include <stddef.h>

/*
 * An entry opened from the store: its decrypted text, whose first line is
 * the password and the other lines its metadata, as pass reads it.
 */
typedef struct pass_gpd_entry {
	char name[PASS_GPD_STORE_PATH_MAX];
	pass_gpd_secret text;
	bool open;
	bool revealed; /* the password is shown */
	size_t top;    /* first metadata line shown */
} pass_gpd_entry;

/* Takes the decrypted text (the secret is moved, *text is emptied). */
void pass_gpd_entry_open(pass_gpd_entry *e, const char *name,
			 pass_gpd_secret *text);

/* Wipes the text and closes the entry. */
void pass_gpd_entry_close(pass_gpd_entry *e);

/* The password: the first line, without its line ending. */
const char *pass_gpd_entry_password(const pass_gpd_entry *e, size_t *len);

/* The lines after the password, and line i of them without its ending
 * (NULL past the last one). A final line ending adds no line. */
size_t pass_gpd_entry_lines(const pass_gpd_entry *e);
const char *pass_gpd_entry_line(const pass_gpd_entry *e, size_t i, size_t *len);

/* Scrolls the metadata by delta lines, rows being shown. */
void pass_gpd_entry_scroll(pass_gpd_entry *e, long delta, int rows);

/* Whether the entry is an OTP entry: its first line is an otpauth:// URI
 * (as pass otp insert writes it), and it has no password. */
bool pass_gpd_entry_is_otp(const pass_gpd_entry *e);

/* Draws the entry in height x width cells at (y, x); the password is
 * masked unless revealed, an otpauth:// URI is shown. The row of the OTP
 * code is left to the caller: the fourth row, or the third one of an OTP
 * entry, whose URI takes the fourth. */
void pass_gpd_entry_draw(const pass_gpd_entry *e, int y, int x, int height,
			 int width);

/* The rows of metadata shown in an area of height rows. */
int pass_gpd_entry_rows(int height);

#endif /* PASS_GPD_ENTRY_H */
