/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Chris <goabonga@pm.me> */

#ifndef PASS_GPD_GIT_H
#define PASS_GPD_GIT_H

#include "gpg.h"

#include <stdbool.h>
#include <stddef.h>

/* The changes of the store and their commit messages, worded like pass
 * (and pass-otp for the OTP secrets and the HOTP counter). */
typedef enum pass_gpd_git_change {
	PASS_GPD_GIT_ADD_GIVEN,	    /* Add given password for %s to store. */
	PASS_GPD_GIT_ADD_GENERATED, /* Add generated password for %s. */
	PASS_GPD_GIT_REPLACE_GENERATED, /* Replace generated password for %s. */
	PASS_GPD_GIT_EDIT,	  /* Edit password for %s using pass-gpd. */
	PASS_GPD_GIT_REMOVE,	  /* Remove %s from store. */
	PASS_GPD_GIT_RENAME,	  /* Rename %s to %s. */
	PASS_GPD_GIT_HOTP,	  /* Increment HOTP counter for %s. */
	PASS_GPD_GIT_OTP_ADD,	  /* Add OTP secret for %s to store. */
	PASS_GPD_GIT_OTP_APPEND,  /* Append OTP secret for %s. */
	PASS_GPD_GIT_OTP_REPLACE, /* Replace OTP secret for %s. */
} pass_gpd_git_change;

/*
 * The commit message of change for the entry name (and to, the new name
 * of a rename). False when an argument is missing or out is too small.
 */
bool pass_gpd_git_message(char *out, size_t cap, pass_gpd_git_change change,
			  const char *name, const char *to);

/* Whether store is the top folder of a git work tree. */
bool pass_gpd_git_is_repo(const char *store);

/* Whether path (relative to store) is in the index of its repository. */
bool pass_gpd_git_tracked(const char *store, const char *path);

/*
 * Like `pass git init`: creates the repository, commits the current
 * contents ("Add current contents of password store."), then the
 * .gitattributes of the gpg diff driver ("Configure git repository for
 * gpg file diff.") and its local configuration. The commits are signed
 * like those of pass_gpd_git_commit().
 */
bool pass_gpd_git_init(const char *store, pass_gpd_gpg *gpg, char *error,
		       size_t cap);

/*
 * Stages the n paths (relative to store; added, modified or removed; "."
 * for the whole work tree) and commits only them with message, by the
 * author and committer of the git configuration (user.name, user.email,
 * or the GIT_AUTHOR_* and GIT_COMMITTER_* variables). The commit is
 * signed with gpg, through its pinentry settings, when the repository
 * sets commit.gpgsign (or pass.signcommits, like pass), with
 * user.signingkey or else the key of the committer's e-mail; a
 * gpg.format other than openpgp is refused. Nothing is committed, and
 * true is returned, when the paths have no change.
 */
bool pass_gpd_git_commit(const char *store, const char *const *paths, size_t n,
			 const char *message, pass_gpd_gpg *gpg, char *error,
			 size_t cap);

#endif /* PASS_GPD_GIT_H */
