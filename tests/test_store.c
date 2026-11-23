/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Chris <goabonga@pm.me> */

#include "store.h"

#include <ftw.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int failures;

#define CHECK(cond)                                                            \
	do {                                                                   \
		if (!(cond)) {                                                 \
			fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, \
				__LINE__, #cond);                              \
			failures++;                                            \
		}                                                              \
	} while (0)

static char root[] = "/tmp/pass-gpd-store-XXXXXX";
static char dir[96];

static void write_file(const char *rel, const char *text)
{
	char path[256];
	FILE *f;

	snprintf(path, sizeof(path), "%s/%s", dir, rel);
	f = fopen(path, "w");
	CHECK(f != NULL);
	if (!f)
		return;
	fputs(text, f);
	fclose(f);
}

static void make_dir(const char *rel)
{
	char path[256];

	snprintf(path, sizeof(path), "%s/%s", dir, rel);
	CHECK(mkdir(path, 0700) == 0);
}

static bool exists(const char *rel)
{
	char path[256];
	struct stat st;

	snprintf(path, sizeof(path), "%s/%s", dir, rel);
	return lstat(path, &st) == 0;
}

static int remove_entry(const char *path, const struct stat *st, int flag,
			struct FTW *ftw)
{
	(void)st;
	(void)flag;
	(void)ftw;
	return remove(path);
}

static void link_to(const char *target, const char *rel)
{
	char path[256];

	snprintf(path, sizeof(path), "%s/%s", dir, rel);
	CHECK(symlink(target, path) == 0);
}

static void populate(void)
{
	char path[256];

	CHECK(mkdir(dir, 0700) == 0);
	write_file(".gpg-id", "# store key\nroot@example.org\n\n");
	write_file("email.gpg", "x");
	write_file("bank.gpg", "x");
	write_file("notes.txt", "x");
	write_file(".hidden.gpg", "x");
	write_file(".gpg", "x");
	make_dir(".git");
	write_file(".git/config.gpg", "x");
	make_dir("web");
	write_file("web/github.gpg", "x");
	write_file("web/a.gpg", "x");
	make_dir("web/work");
	write_file("web/work/.gpg-id", "  work@example.org  # team\n"
				       "\tother@example.org\r\n");
	write_file("web/work/jira.gpg", "x");
	make_dir("web-x");
	write_file("web-x/b.gpg", "x");
	make_dir("empty");
	make_dir("web/work/deep");
	write_file("web/work/deep/x.gpg", "x");
	/* Links: one inside the store, one out of it, a loop. */
	link_to("web/github.gpg", "gh.gpg");
	link_to(root, "outside");
	link_to("..", "web/up");
	snprintf(path, sizeof(path), "%s/secret.gpg", root);
	FILE *f = fopen(path, "w");
	CHECK(f != NULL);
	if (f)
		fclose(f);
}

static void test_open(void)
{
	pass_gpd_store s;
	char error[256] = "", missing[128];

	setenv("PASSWORD_STORE_DIR", dir, 1);
	CHECK(pass_gpd_store_open(&s, error, sizeof(error)));
	CHECK(strcmp(s.dir, dir) == 0);

	snprintf(missing, sizeof(missing), "%s///", dir);
	setenv("PASSWORD_STORE_DIR", missing, 1);
	CHECK(pass_gpd_store_open(&s, error, sizeof(error)));
	CHECK(strcmp(s.dir, dir) == 0);

	snprintf(missing, sizeof(missing), "%s/nope", root);
	setenv("PASSWORD_STORE_DIR", missing, 1);
	CHECK(!pass_gpd_store_open(&s, error, sizeof(error)));
	CHECK(strstr(error, missing) != NULL);

	unsetenv("PASSWORD_STORE_DIR");
	setenv("HOME", root, 1);
	CHECK(!pass_gpd_store_open(&s, error, sizeof(error)));
	CHECK(strstr(error, "/.password-store") != NULL);
	setenv("PASSWORD_STORE_DIR", dir, 1);
}

static void test_entries(const pass_gpd_store *s)
{
	static const char *const expected[] = {
	    "bank",	     "email",	   "gh",
	    "web/a",	     "web/github", "web/work/deep/x",
	    "web/work/jira", "web-x/b",
	};
	pass_gpd_store_list list;
	char error[256] = "";
	size_t n = sizeof(expected) / sizeof(expected[0]);

	CHECK(pass_gpd_store_entries(s, &list, error, sizeof(error)));
	CHECK(list.count == n);
	for (size_t i = 0; i < list.count && i < n; i++) {
		CHECK(strcmp(list.items[i], expected[i]) == 0);
		if (strcmp(list.items[i], expected[i]) != 0)
			fprintf(stderr, "  %zu: %s\n", i, list.items[i]);
	}
	pass_gpd_store_list_free(&list);
	CHECK(list.items == NULL && list.count == 0);
}

static void test_names(const pass_gpd_store *s)
{
	static const char *const bad[] = {
	    "",	  "/etc/passwd", "a//b", "a/",	 "../x", "a/../b", "a/./b", ".",
	    "..", ".git/config", "a/.b", "a\nb", "a\rb", "web/",
	};
	char out[256];

	for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
		CHECK(!pass_gpd_store_valid_name(bad[i]));
		CHECK(!pass_gpd_store_path(s, bad[i], out, sizeof(out)));
	}
	CHECK(!pass_gpd_store_valid_name(NULL));
	CHECK(pass_gpd_store_valid_name("web/github"));
	CHECK(pass_gpd_store_valid_name("a b/c..d"));
	CHECK(pass_gpd_store_path(s, "web/github", out, sizeof(out)));
	char want[256];
	snprintf(want, sizeof(want), "%s/web/github.gpg", dir);
	CHECK(strcmp(out, want) == 0);
	CHECK(!pass_gpd_store_path(s, "web/github", out, 8));
}

static void check_recipients(const pass_gpd_store *s, const char *name,
			     const char *gpg_id, const char *first,
			     const char *second)
{
	pass_gpd_store_list list;
	char error[256] = "", file[256], want[256];

	CHECK(pass_gpd_store_recipients(s, name, &list, file, sizeof(file),
					error, sizeof(error)));
	snprintf(want, sizeof(want), "%s/%s", dir, gpg_id);
	CHECK(strcmp(file, want) == 0);
	CHECK(list.count == (second ? 2U : 1U));
	if (list.count >= 1)
		CHECK(strcmp(list.items[0], first) == 0);
	if (second && list.count >= 2)
		CHECK(strcmp(list.items[1], second) == 0);
	pass_gpd_store_list_free(&list);
}

static void test_recipients(const pass_gpd_store *s)
{
	pass_gpd_store_list list;
	char error[256] = "";

	check_recipients(s, "email", ".gpg-id", "root@example.org", NULL);
	check_recipients(s, "", ".gpg-id", "root@example.org", NULL);
	check_recipients(s, "web/github", ".gpg-id", "root@example.org", NULL);
	check_recipients(s, "web/work/jira", "web/work/.gpg-id",
			 "work@example.org", "other@example.org");
	check_recipients(s, "web/work/deep/x", "web/work/.gpg-id",
			 "work@example.org", "other@example.org");
	check_recipients(s, "new/folder/entry", ".gpg-id", "root@example.org",
			 NULL);
	CHECK(!pass_gpd_store_recipients(s, "../x", &list, NULL, 0, error,
					 sizeof(error)));

	setenv("PASSWORD_STORE_KEY", " AAAA  BBBB\n", 1);
	CHECK(pass_gpd_store_recipients(s, "web/work/jira", &list, NULL, 0,
					error, sizeof(error)));
	CHECK(list.count == 2);
	if (list.count == 2)
		CHECK(strcmp(list.items[0], "AAAA") == 0 &&
		      strcmp(list.items[1], "BBBB") == 0);
	pass_gpd_store_list_free(&list);
	unsetenv("PASSWORD_STORE_KEY");

	write_file("web/work/.gpg-id", "# only comments\n\n");
	CHECK(!pass_gpd_store_recipients(s, "web/work/jira", &list, NULL, 0,
					 error, sizeof(error)));
	CHECK(strstr(error, "no key id") != NULL);
	CHECK(list.items == NULL);

	char path[256];
	snprintf(path, sizeof(path), "%s/.gpg-id", dir);
	unlink(path);
	CHECK(!pass_gpd_store_recipients(s, "email", &list, NULL, 0, error,
					 sizeof(error)));
	CHECK(strstr(error, "no .gpg-id") != NULL);
}

static void test_remove_move(const pass_gpd_store *s)
{
	char error[256] = "";

	CHECK(pass_gpd_store_make_parents(s, "a/b/c/entry", error,
					  sizeof(error)));
	CHECK(exists("a/b/c") && !exists("a/b/c/entry.gpg"));
	write_file("a/b/c/entry.gpg", "x");
	CHECK(!pass_gpd_store_make_parents(s, "email.gpg/x", error,
					   sizeof(error)));
	CHECK(!pass_gpd_store_make_parents(s, "a/../x", error, sizeof(error)));

	CHECK(!pass_gpd_store_move(s, "a/b/c/entry", "bank", false, error,
				   sizeof(error)));
	CHECK(strstr(error, "exists") != NULL);
	CHECK(!pass_gpd_store_move(s, "missing", "other", false, error,
				   sizeof(error)));
	CHECK(!pass_gpd_store_move(s, "email", "email", true, error,
				   sizeof(error)));
	CHECK(!pass_gpd_store_move(s, "email", "../x", true, error,
				   sizeof(error)));
	CHECK(pass_gpd_store_move(s, "a/b/c/entry", "x/y/moved", false, error,
				  sizeof(error)));
	CHECK(exists("x/y/moved.gpg"));
	CHECK(!exists("a"));
	CHECK(pass_gpd_store_move(s, "x/y/moved", "bank", true, error,
				  sizeof(error)));
	CHECK(exists("bank.gpg") && !exists("x"));

	CHECK(
	    pass_gpd_store_remove(s, "web/work/deep/x", error, sizeof(error)));
	CHECK(!exists("web/work/deep") && exists("web/work"));
	CHECK(
	    !pass_gpd_store_remove(s, "web/work/deep/x", error, sizeof(error)));
	CHECK(!pass_gpd_store_remove(s, "../email", error, sizeof(error)));
	CHECK(strstr(error, "invalid") != NULL);
	CHECK(pass_gpd_store_remove(s, "web-x/b", error, sizeof(error)));
	CHECK(!exists("web-x") && exists("empty"));
}

int main(void)
{
	pass_gpd_store s;
	char error[256] = "";

	if (!mkdtemp(root))
		return 1;
	snprintf(dir, sizeof(dir), "%s/store", root);
	unsetenv("PASSWORD_STORE_KEY");
	populate();
	test_open();
	CHECK(pass_gpd_store_open(&s, error, sizeof(error)));
	test_entries(&s);
	test_names(&s);
	test_recipients(&s);
	test_remove_move(&s);
	if (nftw(root, remove_entry, 16, FTW_DEPTH | FTW_PHYS) != 0)
		failures++;
	if (failures) {
		fprintf(stderr, "%d check(s) failed\n", failures);
		return 1;
	}
	puts("all tests passed");
	return 0;
}
