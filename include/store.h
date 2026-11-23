/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Chris <goabonga@pm.me> */

#ifndef PASS_GPD_STORE_H
#define PASS_GPD_STORE_H

#include <stdbool.h>
#include <stddef.h>

#define PASS_GPD_STORE_PATH_MAX 4096

typedef struct pass_gpd_store {
	char dir[PASS_GPD_STORE_PATH_MAX]; /* no trailing slash */
} pass_gpd_store;

/* A dynamically sized list of strings, released by
 * pass_gpd_store_list_free(). */
typedef struct pass_gpd_store_list {
	char **items;
	size_t count;
	size_t cap;
} pass_gpd_store_list;

void pass_gpd_store_list_free(pass_gpd_store_list *list);

/*
 * The store of $PASSWORD_STORE_DIR, or ~/.password-store. False with a
 * message in error when it is not a readable directory.
 */
bool pass_gpd_store_open(pass_gpd_store *s, char *error, size_t cap);

/*
 * The entries of the store, recursively, in the order of `pass ls`: names
 * relative to the store without ".gpg" ("web/github"). Dot files and
 * folders (.git, .gpg-id, ...) and files not ending in ".gpg" are skipped;
 * a symbolic link is followed only when it resolves inside the store.
 */
bool pass_gpd_store_entries(const pass_gpd_store *s, pass_gpd_store_list *out,
			    char *error, size_t cap);

/*
 * Whether name can be written: not empty, not absolute, no empty, ".",
 * ".." or hidden (leading dot) component, no newline or carriage return.
 */
bool pass_gpd_store_valid_name(const char *name);

/* "<dir>/<name>.gpg"; false when name is invalid or does not fit. */
bool pass_gpd_store_path(const pass_gpd_store *s, const char *name, char *out,
			 size_t cap);

/* Creates the folders of the entry name (mode 0700), like `pass insert`. */
bool pass_gpd_store_make_parents(const pass_gpd_store *s, const char *name,
				 char *error, size_t cap);

/*
 * The recipients of the entry name, like pass: $PASSWORD_STORE_KEY when it
 * is set, else the key ids of the nearest .gpg-id found walking up from the
 * folder of the entry to the store root, one per line, the text after '#'
 * and the blank lines ignored. gpg_id receives the path of that file
 * (empty for $PASSWORD_STORE_KEY) when it is not NULL.
 */
bool pass_gpd_store_recipients(const pass_gpd_store *s, const char *name,
			       pass_gpd_store_list *out, char *gpg_id,
			       size_t gpg_id_cap, char *error, size_t cap);

/* Removes the entry name, then its folders left empty, like `pass rm`. */
bool pass_gpd_store_remove(const pass_gpd_store *s, const char *name,
			   char *error, size_t cap);

/*
 * Renames the entry from to to, creating the folders of to and removing
 * those of from left empty, like `pass mv`. An existing to is replaced
 * only when force is true. The entry is not re-encrypted: the caller does
 * it when the recipients of the two folders differ.
 */
bool pass_gpd_store_move(const pass_gpd_store *s, const char *from,
			 const char *to, bool force, char *error, size_t cap);

#endif /* PASS_GPD_STORE_H */
