/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Chris <goabonga@pm.me> */

/* Unit tests of the list of entries, its filter and the entry view. */

#include "browse.h"
#include "entry.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

#define CHECK(cond)                                                            \
	do {                                                                   \
		if (!(cond)) {                                                 \
			fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, \
				__LINE__, #cond);                              \
			failures++;                                            \
		}                                                              \
	} while (0)

enum { ESC = 27 };

static char *names[] = {"email/alice", "web/github", "web/gitlab"};
static const pass_gpd_store_list entries = {names, 3, 3};

static void type(pass_gpd_browse *b, const char *text)
{
	for (; *text; text++)
		pass_gpd_browse_filter_key(b, (unsigned char)*text);
}

static void test_match(void)
{
	CHECK(pass_gpd_browse_match("web/github", ""));
	CHECK(pass_gpd_browse_match("web/github", "git"));
	CHECK(pass_gpd_browse_match("web/github", "GIT"));
	CHECK(pass_gpd_browse_match("web/github", "web hub"));
	CHECK(pass_gpd_browse_match("web/github", "  hub  "));
	CHECK(!pass_gpd_browse_match("web/github", "lab"));
	CHECK(!pass_gpd_browse_match("web/github", "web lab"));
	CHECK(!pass_gpd_browse_match("git", "github"));
}

static void test_list(void)
{
	pass_gpd_browse b = {0};

	CHECK(pass_gpd_browse_set(&b, &entries));
	CHECK(b.count == 3);
	CHECK(strcmp(pass_gpd_browse_selected(&b), "email/alice") == 0);
	CHECK(pass_gpd_browse_key(&b, KEY_DOWN, 10));
	CHECK(strcmp(pass_gpd_browse_selected(&b), "web/github") == 0);
	CHECK(pass_gpd_browse_key(&b, KEY_END, 10));
	CHECK(strcmp(pass_gpd_browse_selected(&b), "web/gitlab") == 0);
	/* Enter belongs to the open action. */
	CHECK(!pass_gpd_browse_key(&b, '\n', 10));
	CHECK(pass_gpd_browse_select(&b, "email/alice"));
	CHECK(!pass_gpd_browse_select(&b, "nothing"));
	CHECK(pass_gpd_browse_rows(&b, 10) == 10);
	pass_gpd_browse_free(&b);
	CHECK(pass_gpd_browse_selected(&b) == NULL);
}

static void test_filter(void)
{
	pass_gpd_browse b = {0};

	CHECK(pass_gpd_browse_set(&b, &entries));
	pass_gpd_browse_select(&b, "web/gitlab");
	pass_gpd_browse_filter(&b);
	CHECK(b.filtering);
	CHECK(pass_gpd_browse_rows(&b, 10) == 9);
	type(&b, "git");
	CHECK(b.count == 2);
	/* The selection stays on the entry while it matches. */
	CHECK(strcmp(pass_gpd_browse_selected(&b), "web/gitlab") == 0);
	pass_gpd_browse_filter_key(&b, KEY_UP);
	CHECK(strcmp(pass_gpd_browse_selected(&b), "web/github") == 0);
	type(&b, "x");
	CHECK(b.count == 0);
	CHECK(pass_gpd_browse_selected(&b) == NULL);
	pass_gpd_browse_filter_key(&b, KEY_BACKSPACE);
	CHECK(b.count == 2);
	/* Enter keeps the filter and gives the keys back to the list. */
	pass_gpd_browse_filter_key(&b, '\n');
	CHECK(!b.filtering);
	CHECK(strcmp(b.filter, "git") == 0);
	CHECK(b.count == 2);
	/* Esc in the list clears it. */
	CHECK(pass_gpd_browse_key(&b, ESC, 10));
	CHECK(b.count == 3 && b.filter[0] == '\0');
	/* Esc in the filter clears it too. */
	pass_gpd_browse_filter(&b);
	type(&b, "alice");
	CHECK(b.count == 1);
	pass_gpd_browse_filter_key(&b, ESC);
	CHECK(!b.filtering && b.count == 3);
	pass_gpd_browse_free(&b);
}

static void test_mouse(void)
{
	pass_gpd_browse b = {0};

	CHECK(pass_gpd_browse_set(&b, &entries));
	/* A first click selects, a click on the selection opens. */
	CHECK(!pass_gpd_browse_mouse(&b, 1, BUTTON1_PRESSED, 10));
	CHECK(strcmp(pass_gpd_browse_selected(&b), "web/github") == 0);
	CHECK(pass_gpd_browse_mouse(&b, 1, BUTTON1_PRESSED, 10));
	CHECK(!pass_gpd_browse_mouse(&b, 8, BUTTON1_PRESSED, 10));
	CHECK(!pass_gpd_browse_mouse(&b, 0, BUTTON5_PRESSED, 10));
	CHECK(strcmp(pass_gpd_browse_selected(&b), "web/gitlab") == 0);
	CHECK(!pass_gpd_browse_mouse(&b, 0, BUTTON4_PRESSED, 10));
	CHECK(strcmp(pass_gpd_browse_selected(&b), "web/github") == 0);
	pass_gpd_browse_free(&b);
}

static void test_empty(void)
{
	pass_gpd_browse b = {0};

	CHECK(pass_gpd_browse_set(&b, NULL));
	CHECK(b.count == 0);
	CHECK(pass_gpd_browse_selected(&b) == NULL);
	CHECK(!pass_gpd_browse_key(&b, KEY_DOWN, 10));
	CHECK(!pass_gpd_browse_mouse(&b, 0, BUTTON1_PRESSED, 10));
	pass_gpd_browse_free(&b);
}

/* A secret holding a copy of text, as gpg would give it. */
static pass_gpd_secret secret(const char *text)
{
	pass_gpd_secret s = {0};

	s.len = strlen(text);
	s.cap = s.len + 1;
	s.data = malloc(s.cap);
	if (s.data)
		memcpy(s.data, text, s.cap);
	return s;
}

static bool line_is(const pass_gpd_entry *e, size_t i, const char *want)
{
	size_t n;
	const char *line = pass_gpd_entry_line(e, i, &n);

	return line && n == strlen(want) && memcmp(line, want, n) == 0;
}

static void test_entry(void)
{
	pass_gpd_entry e = {0};
	pass_gpd_secret s = secret("hunter2\r\nlogin: me\n\nurl: x\n");
	size_t n;

	pass_gpd_entry_open(&e, "web/site", &s);
	CHECK(s.data == NULL);
	CHECK(e.open && !e.revealed);
	CHECK(strcmp(e.name, "web/site") == 0);
	const char *password = pass_gpd_entry_password(&e, &n);
	CHECK(n == 7 && memcmp(password, "hunter2", 7) == 0);
	CHECK(pass_gpd_entry_lines(&e) == 3);
	CHECK(line_is(&e, 0, "login: me"));
	CHECK(line_is(&e, 1, ""));
	CHECK(line_is(&e, 2, "url: x"));
	CHECK(pass_gpd_entry_line(&e, 3, &n) == NULL && n == 0);
	pass_gpd_entry_scroll(&e, 5, 2);
	CHECK(e.top == 1);
	pass_gpd_entry_scroll(&e, -5, 2);
	CHECK(e.top == 0);
	pass_gpd_entry_close(&e);
	CHECK(!e.open && e.text.data == NULL);
	CHECK(pass_gpd_entry_lines(&e) == 0);
	password = pass_gpd_entry_password(&e, &n);
	CHECK(n == 0 && password[0] == '\0');
}

static void test_entry_without_metadata(void)
{
	pass_gpd_entry e = {0};
	pass_gpd_secret s = secret("only");
	size_t n;

	pass_gpd_entry_open(&e, "a", &s);
	pass_gpd_entry_password(&e, &n);
	CHECK(n == 4);
	CHECK(pass_gpd_entry_lines(&e) == 0);
	pass_gpd_entry_close(&e);
	s = secret("pw\nlast line without ending");
	pass_gpd_entry_open(&e, "a", &s);
	CHECK(pass_gpd_entry_lines(&e) == 1);
	CHECK(line_is(&e, 0, "last line without ending"));
	pass_gpd_entry_close(&e);
	CHECK(pass_gpd_entry_rows(10) == 6);
	CHECK(pass_gpd_entry_rows(2) == 0);
}

static void test_otp_entry(void)
{
	pass_gpd_entry e = {0};
	pass_gpd_secret s = secret("otpauth://totp/a?secret=MY\nnote\n");

	CHECK(!pass_gpd_entry_is_otp(&e));
	pass_gpd_entry_open(&e, "otp/a", &s);
	CHECK(pass_gpd_entry_is_otp(&e));
	CHECK(pass_gpd_entry_lines(&e) == 1 && line_is(&e, 0, "note"));
	pass_gpd_entry_close(&e);
	s = secret("hunter2\notpauth://totp/a?secret=MY\n");
	pass_gpd_entry_open(&e, "mixed/a", &s);
	CHECK(!pass_gpd_entry_is_otp(&e));
	pass_gpd_entry_close(&e);
	s = secret("otpauth:/");
	pass_gpd_entry_open(&e, "short", &s);
	CHECK(!pass_gpd_entry_is_otp(&e));
	pass_gpd_entry_close(&e);
}

int main(void)
{
	test_match();
	test_list();
	test_filter();
	test_mouse();
	test_empty();
	test_entry();
	test_entry_without_metadata();
	test_otp_entry();
	if (failures) {
		fprintf(stderr, "%d check(s) failed\n", failures);
		return 1;
	}
	puts("all tests passed");
	return 0;
}
