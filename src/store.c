/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Chris <goabonga@pm.me> */

#include "store.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

enum { DEPTH_MAX = 64 };

static const char suffix[] = ".gpg";
#define SUFFIX_LEN (sizeof(suffix) - 1)

static bool failure(char *error, size_t cap, const char *what, const char *path,
		    int err)
{
	if (error && cap)
		snprintf(error, cap, "%s %s: %s", what, path, strerror(err));
	return false;
}

static bool message(char *error, size_t cap, const char *text, const char *name)
{
	if (error && cap)
		snprintf(error, cap, "%s: %s", name, text);
	return false;
}

void pass_gpd_store_list_free(pass_gpd_store_list *list)
{
	for (size_t i = 0; i < list->count; i++)
		free(list->items[i]);
	free((void *)list->items);
	list->items = NULL;
	list->count = list->cap = 0;
}

static bool push(pass_gpd_store_list *list, const char *text, size_t len)
{
	if (len >= PASS_GPD_STORE_PATH_MAX)
		return false;
	if (list->count == list->cap) {
		size_t cap = list->cap ? list->cap * 2 : 16;
		char **items =
		    (char **)realloc((void *)list->items, cap * sizeof(*items));
		if (!items)
			return false;
		list->items = items;
		list->cap = cap;
	}
	char *copy = malloc(len + 1);
	if (!copy)
		return false;
	memcpy(copy, text, len);
	copy[len] = '\0';
	list->items[list->count++] = copy;
	return true;
}

bool pass_gpd_store_open(pass_gpd_store *s, char *error, size_t cap)
{
	const char *env = getenv("PASSWORD_STORE_DIR"), *home = getenv("HOME");
	struct stat st;
	int n;

	if (env && *env)
		n = snprintf(s->dir, sizeof(s->dir), "%s", env);
	else if (home && *home)
		n = snprintf(s->dir, sizeof(s->dir), "%s/.password-store",
			     home);
	else
		return message(error, cap, "HOME is not set",
			       "PASSWORD_STORE_DIR");
	if (n < 0 || (size_t)n >= sizeof(s->dir))
		return message(error, cap, "path too long",
			       "PASSWORD_STORE_DIR");
	while (n > 1 && s->dir[n - 1] == '/')
		s->dir[--n] = '\0';
	if (stat(s->dir, &st) != 0)
		return failure(error, cap, "cannot open", s->dir, errno);
	if (!S_ISDIR(st.st_mode))
		return failure(error, cap, "cannot open", s->dir, ENOTDIR);
	return true;
}

/* '/' sorts before every other character, so a folder is listed right
 * after the entries sharing its name prefix, as tree does it. */
static int compare(const void *a, const void *b)
{
	const unsigned char *x = *(const unsigned char *const *)a;
	const unsigned char *y = *(const unsigned char *const *)b;

	while (*x && *x == *y) {
		x++;
		y++;
	}
	int cx = *x == '/' ? 1 : *x, cy = *y == '/' ? 1 : *y;
	return (cx > cy) - (cx < cy);
}

typedef struct walk {
	const pass_gpd_store *s;
	char root[PASS_GPD_STORE_PATH_MAX]; /* real path of the store */
	char *stack[DEPTH_MAX];		    /* real paths of the open folders */
	size_t depth;
	pass_gpd_store_list *out;
	char *error;
	size_t cap;
} walk;

static bool inside(const walk *w, const char *real)
{
	size_t n = strlen(w->root);

	if (strncmp(real, w->root, n) != 0)
		return false;
	return real[n] == '\0' || real[n] == '/' || (n == 1 && *real == '/');
}

static bool visit(walk *w, const char *rel);

static bool visit_folder(walk *w, const char *path, const char *rel)
{
	char *real = realpath(path, NULL);
	bool ok = true;

	if (!real)
		return true;
	if (!inside(w, real) || w->depth == DEPTH_MAX) {
		free(real);
		return true;
	}
	for (size_t i = 0; i < w->depth; i++) {
		if (strcmp(w->stack[i], real) == 0) {
			free(real); /* a loop of links */
			return true;
		}
	}
	w->stack[w->depth++] = real;
	ok = visit(w, rel);
	free(w->stack[--w->depth]);
	return ok;
}

static bool visit_entry(walk *w, const char *rel, const char *name)
{
	char path[PASS_GPD_STORE_PATH_MAX], child[PASS_GPD_STORE_PATH_MAX];
	struct stat st;
	int n = snprintf(child, sizeof(child), "%s%s%s", rel, *rel ? "/" : "",
			 name);

	if (n < 0 || (size_t)n >= sizeof(child))
		return true;
	n = snprintf(path, sizeof(path), "%s/%s", w->s->dir, child);
	if (n < 0 || (size_t)n >= sizeof(path))
		return true;
	if (lstat(path, &st) != 0)
		return true;
	if (S_ISLNK(st.st_mode)) {
		char *real = realpath(path, NULL);
		bool ok = real && inside(w, real) && stat(real, &st) == 0;
		free(real);
		if (!ok)
			return true;
	}
	if (S_ISDIR(st.st_mode))
		return visit_folder(w, path, child);
	size_t len = strlen(child);
	if (!S_ISREG(st.st_mode) || strlen(name) <= SUFFIX_LEN ||
	    strcmp(child + len - SUFFIX_LEN, suffix) != 0)
		return true;
	if (!push(w->out, child, len - SUFFIX_LEN))
		return failure(w->error, w->cap, "cannot list", w->s->dir,
			       ENOMEM);
	return true;
}

static bool visit(walk *w, const char *rel)
{
	char path[PASS_GPD_STORE_PATH_MAX];
	struct dirent *e;
	DIR *d;
	bool ok = true;

	int n = snprintf(path, sizeof(path), "%s%s%s", w->s->dir,
			 *rel ? "/" : "", rel);

	if (n < 0 || (size_t)n >= sizeof(path))
		return true;
	d = opendir(path);
	if (!d)
		return *rel ? true
			    : failure(w->error, w->cap, "cannot list", path,
				      errno);
	while (ok) {
		e = readdir(d);
		if (!e)
			break;
		if (e->d_name[0] != '.')
			ok = visit_entry(w, rel, e->d_name);
	}
	closedir(d);
	return ok;
}

bool pass_gpd_store_entries(const pass_gpd_store *s, pass_gpd_store_list *out,
			    char *error, size_t cap)
{
	walk w = {.s = s, .out = out, .error = error, .cap = cap};
	char *real = realpath(s->dir, NULL);
	bool ok;

	out->items = NULL;
	out->count = out->cap = 0;
	if (!real)
		return failure(error, cap, "cannot list", s->dir, errno);
	snprintf(w.root, sizeof(w.root), "%s", real);
	w.stack[w.depth++] = real;
	ok = visit(&w, "");
	free(w.stack[--w.depth]);
	if (!ok) {
		pass_gpd_store_list_free(out);
		return false;
	}
	if (out->count)
		qsort((void *)out->items, out->count, sizeof(*out->items),
		      compare);
	return true;
}

bool pass_gpd_store_valid_name(const char *name)
{
	const char *p = name;

	if (!name || !*name || *name == '/')
		return false;
	while (*p) {
		const char *end = strchr(p, '/');
		size_t len = end ? (size_t)(end - p) : strlen(p);
		if (len == 0 || p[0] == '.')
			return false; /* empty, ".", ".." or hidden */
		for (size_t i = 0; i < len; i++) {
			if (p[i] == '\n' || p[i] == '\r')
				return false;
		}
		if (!end)
			break;
		p = end + 1;
		if (!*p)
			return false; /* trailing slash */
	}
	return true;
}

bool pass_gpd_store_path(const pass_gpd_store *s, const char *name, char *out,
			 size_t cap)
{
	if (!pass_gpd_store_valid_name(name))
		return false;
	int n = snprintf(out, cap, "%s/%s%s", s->dir, name, suffix);
	return n >= 0 && (size_t)n < cap;
}

static bool invalid(const char *name, char *error, size_t cap)
{
	return message(error, cap, "invalid entry name", name ? name : "");
}

bool pass_gpd_store_make_parents(const pass_gpd_store *s, const char *name,
				 char *error, size_t cap)
{
	char path[PASS_GPD_STORE_PATH_MAX];
	size_t base = strlen(s->dir) + 1;

	if (!pass_gpd_store_path(s, name, path, sizeof(path)))
		return invalid(name, error, cap);
	for (char *p = path + base; (p = strchr(p, '/')); p++) {
		struct stat st;
		*p = '\0';
		if (mkdir(path, 0700) != 0) {
			int err = errno;
			if (err != EEXIST)
				return failure(error, cap, "cannot create",
					       path, err);
			if (stat(path, &st) != 0 || !S_ISDIR(st.st_mode))
				return failure(error, cap, "cannot create",
					       path, ENOTDIR);
		}
		*p = '/';
	}
	return true;
}

/* Removes the folders of name left empty, from the deepest one. */
static void remove_parents(const pass_gpd_store *s, const char *name)
{
	char path[PASS_GPD_STORE_PATH_MAX];
	size_t base = strlen(s->dir) + 1;
	char *slash;

	int n = snprintf(path, sizeof(path), "%s/%s", s->dir, name);

	if (n < 0 || (size_t)n >= sizeof(path))
		return;
	while ((slash = strrchr(path + base, '/'))) {
		*slash = '\0';
		if (rmdir(path) != 0)
			break;
	}
}

static bool blank(char c)
{
	return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

/* Adds the text of line before '#', trimmed, when it is not empty. */
static bool push_line(pass_gpd_store_list *out, const char *line, size_t len)
{
	size_t start = 0, end = 0;

	while (end < len && line[end] != '#')
		end++;
	while (start < end && blank(line[start]))
		start++;
	while (end > start && blank(line[end - 1]))
		end--;
	return end == start || push(out, line + start, end - start);
}

static bool read_ids(const char *file, pass_gpd_store_list *out, char *error,
		     size_t cap)
{
	FILE *f = fopen(file, "r");
	char line[1024];

	if (!f)
		return failure(error, cap, "cannot read", file, errno);
	while (fgets(line, sizeof(line), f)) {
		if (!push_line(out, line, strnlen(line, sizeof(line)))) {
			fclose(f);
			return failure(error, cap, "cannot read", file, ENOMEM);
		}
	}
	fclose(f);
	if (out->count == 0)
		return message(error, cap, "no key id", file);
	return true;
}

/* The key ids of $PASSWORD_STORE_KEY, separated by blanks. */
static bool split_ids(const char *keys, pass_gpd_store_list *out, char *error,
		      size_t cap)
{
	size_t len = strnlen(keys, PASS_GPD_STORE_PATH_MAX), start = 0;

	for (size_t i = 0; i <= len; i++) {
		if (i < len && !blank(keys[i]))
			continue;
		if (i > start && !push(out, keys + start, i - start))
			return failure(error, cap, "cannot read",
				       "PASSWORD_STORE_KEY", ENOMEM);
		start = i + 1;
	}
	if (out->count == 0)
		return message(error, cap, "no key id", "PASSWORD_STORE_KEY");
	return true;
}

bool pass_gpd_store_recipients(const pass_gpd_store *s, const char *name,
			       pass_gpd_store_list *out, char *gpg_id,
			       size_t gpg_id_cap, char *error, size_t cap)
{
	const char *keys = getenv("PASSWORD_STORE_KEY");
	char folder[PASS_GPD_STORE_PATH_MAX], file[PASS_GPD_STORE_PATH_MAX];
	size_t base = strlen(s->dir);
	bool ok;

	out->items = NULL;
	out->count = out->cap = 0;
	if (gpg_id && gpg_id_cap)
		*gpg_id = '\0';
	if (*name && !pass_gpd_store_valid_name(name))
		return invalid(name, error, cap);
	if (keys && *keys) {
		ok = split_ids(keys, out, error, cap);
		if (!ok)
			pass_gpd_store_list_free(out);
		return ok;
	}
	int n = snprintf(folder, sizeof(folder), "%s/%s", s->dir, name);
	if (n < 0 || (size_t)n >= sizeof(folder))
		return invalid(name, error, cap);
	*strrchr(folder, '/') = '\0'; /* the folder of the entry */
	for (;;) {
		struct stat st;
		n = snprintf(file, sizeof(file), "%s/.gpg-id", folder);
		if (n > 0 && (size_t)n < sizeof(file) && stat(file, &st) == 0 &&
		    S_ISREG(st.st_mode))
			break;
		if (strlen(folder) <= base)
			return message(error, cap,
				       "no .gpg-id in the store, run pass init",
				       s->dir);
		*strrchr(folder, '/') = '\0';
	}
	if (gpg_id && gpg_id_cap)
		snprintf(gpg_id, gpg_id_cap, "%s", file);
	ok = read_ids(file, out, error, cap);
	if (!ok)
		pass_gpd_store_list_free(out);
	return ok;
}

bool pass_gpd_store_remove(const pass_gpd_store *s, const char *name,
			   char *error, size_t cap)
{
	char path[PASS_GPD_STORE_PATH_MAX];

	if (!pass_gpd_store_path(s, name, path, sizeof(path)))
		return invalid(name, error, cap);
	if (unlink(path) != 0)
		return failure(error, cap, "cannot remove", path, errno);
	remove_parents(s, name);
	return true;
}

bool pass_gpd_store_move(const pass_gpd_store *s, const char *from,
			 const char *to, bool force, char *error, size_t cap)
{
	char src[PASS_GPD_STORE_PATH_MAX], dst[PASS_GPD_STORE_PATH_MAX];
	struct stat st;

	if (!pass_gpd_store_path(s, from, src, sizeof(src)))
		return invalid(from, error, cap);
	if (!pass_gpd_store_path(s, to, dst, sizeof(dst)))
		return invalid(to, error, cap);
	if (strcmp(src, dst) == 0)
		return message(error, cap, "same source and destination", to);
	if (lstat(src, &st) != 0)
		return failure(error, cap, "cannot move", src, errno);
	if (!force && lstat(dst, &st) == 0)
		return failure(error, cap, "cannot move to", dst, EEXIST);
	if (!pass_gpd_store_make_parents(s, to, error, cap))
		return false;
	if (rename(src, dst) != 0) {
		int err = errno;
		remove_parents(s, to);
		return failure(error, cap, "cannot move to", dst, err);
	}
	remove_parents(s, from);
	return true;
}
