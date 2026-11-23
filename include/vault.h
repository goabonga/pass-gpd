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
	/* Decrypts path for a re-encryption (the caller's pinentry
	 * handling); NULL: pass_gpd_gpg_decrypt(). */
	bool (*decrypt)(void *data, const char *path, pass_gpd_secret *out,
			char *error, size_t cap);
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
 * for name (and to, the new name of a rename), when the vault commits. A
 * path neither on disk nor tracked by git (an entry removed before git
 * tracked it) is left out; nothing is committed when none is left.
 */
bool pass_gpd_vault_commit(const pass_gpd_vault *v, const char *const *paths,
			   size_t n, pass_gpd_git_change change,
			   const char *name, const char *to, char *error,
			   size_t cap);

/*
 * Writes the entry name with the len bytes of text, encrypted for the
 * recipients of its folder (creating the folders), atomically, then
 * commits it with the message of change.
 */
bool pass_gpd_vault_write(const pass_gpd_vault *v, const char *name,
			  const char *text, size_t len,
			  pass_gpd_git_change change, char *error, size_t cap);

/* Removes the entry name and commits it, like `pass rm`. */
bool pass_gpd_vault_remove(const pass_gpd_vault *v, const char *name,
			   char *error, size_t cap);

/*
 * Renames the entry from to to (replacing an existing to only with
 * force), like `pass mv`: re-encrypted for the recipients of its new
 * folder when they differ from those of the old one, then committed.
 */
bool pass_gpd_vault_move(const pass_gpd_vault *v, const char *from,
			 const char *to, bool force, char *error, size_t cap);

/* Whether the entry name exists. */
bool pass_gpd_vault_exists(const pass_gpd_vault *v, const char *name);

#endif /* PASS_GPD_VAULT_H */
