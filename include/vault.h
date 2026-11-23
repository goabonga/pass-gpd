/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Chris <goabonga@pm.me> */

#ifndef PASS_GPD_VAULT_H
#define PASS_GPD_VAULT_H

#include "git.h"
#include "gpg.h"
#include "store.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

/*
 * The changes of the store as pass makes them: files written through gpg,
 * then committed to the git repository of the store when there is one.
 */
typedef struct pass_gpd_vault {
	const pass_gpd_store *store;
	pass_gpd_gpg *gpg;
	bool git; /* commit the changes, signed through gpg */
	void *data;
} pass_gpd_vault;

/*
 * Like `pass init ID...` on a new store: creates the folder dir (mode
 * 0700) when it is missing and writes its .gpg-id with the n ids; with
 * git, makes it a git repository like `pass git init`. A store that
 * already has a .gpg-id is refused: its entries would need re-encrypting.
 */
bool pass_gpd_vault_create(const char *dir, const char *const *ids, size_t n,
			   bool git, char *error, size_t cap);

/*
 * `pass-gpd --init ID...`: creates the store of $PASSWORD_STORE_DIR (or
 * ~/.password-store), with git when the configuration enables it. Returns
 * the exit status: 0, 1 on an error, 2 without an id.
 */
int pass_gpd_vault_init_command(int argc, char **argv, FILE *out, FILE *err);

/*
 * Commits the n paths (relative to the store) with the message of change
 * for name (and to, the new name of a rename), when the vault commits.
 */
bool pass_gpd_vault_commit(const pass_gpd_vault *v, const char *const *paths,
			   size_t n, pass_gpd_git_change change,
			   const char *name, const char *to, char *error,
			   size_t cap);

#endif /* PASS_GPD_VAULT_H */
