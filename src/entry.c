/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Chris <goabonga@pm.me> */

#include "entry.h"

#include <ctui/text.h>
#include <ctui/theme.h>
#include <stdio.h>
#include <string.h>

/* Rows above the metadata: the name, a blank row, the password and the
 * OTP code, or for an OTP entry the OTP code and its URI. */
enum { HEADER_ROWS = 4, LABEL_COLS = 10 };

void pass_gpd_entry_open(pass_gpd_entry *e, const char *name,
			 pass_gpd_secret *text)
{
	pass_gpd_entry_close(e);
	snprintf(e->name, sizeof(e->name), "%s", name);
	e->text = *text;
	memset(text, 0, sizeof(*text));
	e->open = true;
}

void pass_gpd_entry_close(pass_gpd_entry *e)
{
	pass_gpd_secret_free(&e->text);
	e->open = e->revealed = false;
	e->top = 0;
	e->name[0] = '\0';
}

static size_t line_length(const char *s, size_t left)
{
	size_t n = 0;

	while (n < left && s[n] != '\n')
		n++;
	return n;
}

/* Without the carriage return of a CRLF line. */
static size_t trimmed(const char *s, size_t n)
{
	return n && s[n - 1] == '\r' ? n - 1 : n;
}

const char *pass_gpd_entry_password(const pass_gpd_entry *e, size_t *len)
{
	if (!e->text.data) {
		*len = 0;
		return "";
	}
	*len = trimmed(e->text.data, line_length(e->text.data, e->text.len));
	return e->text.data;
}

bool pass_gpd_entry_is_otp(const pass_gpd_entry *e)
{
	static const char scheme[] = "otpauth://";

	return e->text.data && e->text.len >= sizeof(scheme) - 1 &&
	       !strncmp(e->text.data, scheme, sizeof(scheme) - 1);
}

/* The start of the metadata, or NULL when there is none. */
static const char *metadata(const pass_gpd_entry *e, size_t *left)
{
	size_t n;

	if (!e->text.data)
		return NULL;
	n = line_length(e->text.data, e->text.len);
	if (n + 1 >= e->text.len)
		return NULL;
	*left = e->text.len - n - 1;
	return e->text.data + n + 1;
}

size_t pass_gpd_entry_lines(const pass_gpd_entry *e)
{
	size_t left = 0, count = 0;
	const char *s = metadata(e, &left);

	while (s && left) {
		size_t n = line_length(s, left);
		count++;
		if (n >= left)
			break;
		s += n + 1;
		left -= n + 1;
	}
	return count;
}

const char *pass_gpd_entry_line(const pass_gpd_entry *e, size_t i, size_t *len)
{
	size_t left = 0;
	const char *s = metadata(e, &left);

	while (s && left) {
		size_t n = line_length(s, left);
		if (i-- == 0) {
			*len = trimmed(s, n);
			return s;
		}
		if (n >= left)
			break;
		s += n + 1;
		left -= n + 1;
	}
	*len = 0;
	return NULL;
}

int pass_gpd_entry_rows(int height)
{
	return height > HEADER_ROWS ? height - HEADER_ROWS : 0;
}

void pass_gpd_entry_scroll(pass_gpd_entry *e, long delta, int rows)
{
	size_t lines = pass_gpd_entry_lines(e);
	size_t shown = rows > 0 ? (size_t)rows : 0;
	size_t max = lines > shown ? lines - shown : 0;

	if (delta < 0)
		e->top = (size_t)-delta > e->top ? 0 : e->top - (size_t)-delta;
	else
		e->top += (size_t)delta;
	if (e->top > max)
		e->top = max;
}

/* Draws n bytes of s, which need not be NUL-terminated. */
static void put_bytes(int y, int x, int width, const char *s, size_t n,
		      int attr)
{
	char line[CTUI_TEXT_MAX];

	if (n >= sizeof(line))
		n = sizeof(line) - 1;
	memcpy(line, s, n);
	line[n] = '\0';
	ctui_put(y, x, width, line, attr);
	explicit_bzero(line, sizeof(line));
}

void pass_gpd_entry_draw(const pass_gpd_entry *e, int y, int x, int height,
			 int width)
{
	int body = ctui_attr(CTUI_PAIR_BODY, false);
	int muted = ctui_attr(CTUI_PAIR_MUTED, false);
	size_t len;
	const char *password = pass_gpd_entry_password(e, &len);

	if (height < 1 || width < 1)
		return;
	ctui_put(y, x + 1, width - 1, e->name,
		 ctui_attr(CTUI_PAIR_HEADING, true));
	if (height < 3)
		return;
	int value = width - LABEL_COLS - 1;
	if (pass_gpd_entry_is_otp(e)) {
		/* No password: its URI, in clear under the OTP code. */
		if (height < 4)
			return;
		ctui_put(y + 3, x + 1, LABEL_COLS, "URI", muted);
		if (value > 0)
			put_bytes(y + 3, x + 1 + LABEL_COLS, value, password,
				  len, body);
	} else {
		ctui_put(y + 2, x + 1, LABEL_COLS, "Password", muted);
		if (value > 0 && e->revealed)
			put_bytes(y + 2, x + 1 + LABEL_COLS, value, password,
				  len, body);
		else if (value > 0)
			ctui_put(y + 2, x + 1 + LABEL_COLS, value,
				 len ? "************" : "", body);
	}
	int rows = pass_gpd_entry_rows(height);
	for (int r = 0; r < rows; r++) {
		size_t n;
		const char *line =
		    pass_gpd_entry_line(e, e->top + (size_t)r, &n);
		if (!line)
			break;
		put_bytes(y + HEADER_ROWS + r, x + 1, width - 1, line, n, body);
	}
}
