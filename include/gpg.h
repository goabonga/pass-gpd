/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Chris <goabonga@pm.me> */

#ifndef PASS_GPD_GPG_H
#define PASS_GPD_GPG_H

#include <stdbool.h>
#include <stddef.h>

/*
 * Asks the passphrase of a key: uid_hint ("KEYID User <mail>") and info
 * come from gpg, previous_was_bad is true when the last answer was wrong.
 * Writes the passphrase (NUL-terminated) in out and returns true, or
 * returns false when the user cancels.
 */
typedef bool (*pass_gpd_gpg_ask)(void *data, const char *uid_hint,
				 const char *info, bool previous_was_bad,
				 char *out, size_t cap);

typedef enum pass_gpd_gpg_pinentry {
	PASS_GPD_GPG_PINENTRY_INTERNAL, /* loopback through the ask hook */
	PASS_GPD_GPG_PINENTRY_GPG,	/* the pinentry of gpg-agent */
} pass_gpd_gpg_pinentry;

typedef struct pass_gpd_gpg {
	struct gpgme_context *ctx;
	pass_gpd_gpg_pinentry mode;
	pass_gpd_gpg_ask ask;
	void *ask_data;
	/* Called with true before a signature in the gpg mode, whose
	 * pinentry of gpg-agent may take the terminal, and with false
	 * after; may be NULL. */
	void (*suspend)(void *data, bool suspended);
	void *suspend_data;
	/* True once the agent refused the loopback pinentry and the gpg
	 * pinentry was used instead, so the interface can tell the user. */
	bool fell_back;
	bool cancelled; /* the last operation was cancelled by the hook */
	bool retrying;	/* internal: the last passphrase was wrong */
	bool probed;	/* internal: the agent was asked about loopback */
} pass_gpd_gpg;

/* A buffer of secret bytes, locked in memory when possible; data is
 * NUL-terminated after len bytes. */
typedef struct pass_gpd_secret {
	char *data;
	size_t len;
	size_t cap;
	bool locked;
} pass_gpd_secret;

/* Wipes, unlocks and releases the secret; safe on a zeroed secret. */
void pass_gpd_secret_free(pass_gpd_secret *secret);

/*
 * Forbids core dumps and ptrace attachment by other processes of the
 * user, so secrets never reach the disk; call once at startup. False
 * when one of the two settings failed.
 */
bool pass_gpd_gpg_harden(void);

/*
 * An OpenPGP context producing binary output, like pass. ask is required
 * for PASS_GPD_GPG_PINENTRY_INTERNAL.
 */
bool pass_gpd_gpg_init(pass_gpd_gpg *g, pass_gpd_gpg_pinentry mode,
		       pass_gpd_gpg_ask ask, void *data, char *error,
		       size_t cap);
void pass_gpd_gpg_free(pass_gpd_gpg *g);

/*
 * In the internal mode, asks gpg-agent once (over its Assuan socket)
 * whether it allows the loopback pinentry. When it refuses, gpg would
 * silently use the agent's own pinentry: switches to the gpg mode and sets
 * fell_back, so that the caller can give it the terminal and tell the
 * user. Called by pass_gpd_gpg_decrypt(); returns fell_back.
 */
bool pass_gpd_gpg_check_loopback(pass_gpd_gpg *g);

/*
 * Decrypts the file path into out (released by pass_gpd_secret_free). In
 * the internal mode, falls back to the gpg pinentry and sets fell_back
 * when the agent refuses the loopback pinentry.
 */
bool pass_gpd_gpg_decrypt(pass_gpd_gpg *g, const char *path,
			  pass_gpd_secret *out, char *error, size_t cap);

/*
 * Encrypts data for the n recipients (key ids, fingerprints or e-mails,
 * trusted like pass does) into path, atomically: a temporary file of
 * mode 0600 in the folder of path, synced, then renamed over path. The
 * folder must exist.
 */
bool pass_gpd_gpg_encrypt(pass_gpd_gpg *g, const char *const *recipients,
			  size_t n, const char *data, size_t len,
			  const char *path, char *error, size_t cap);

/*
 * Signs the len bytes of data with the secret key matching key (a key id,
 * a fingerprint or an e-mail address "<user@host>"): an armored detached
 * OpenPGP signature in *out, malloc()ed and NUL-terminated. The passphrase
 * is asked like for a decryption.
 */
bool pass_gpd_gpg_sign(pass_gpd_gpg *g, const char *key, const char *data,
		       size_t len, char **out, char *error, size_t cap);

#endif /* PASS_GPD_GPG_H */
