/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Chris <goabonga@pm.me> */

#include "gpg.h"

#include <errno.h>
#include <fcntl.h>
#include <gpgme.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

enum { PASSPHRASE_MAX = 1024, PASSPHRASE_TRIES = 3, SECRET_MIN = 256 };

static bool failure(char *error, size_t cap, const char *what, const char *path,
		    gpgme_error_t err)
{
	if (error && cap)
		snprintf(error, cap, "%s %s: %s", what, path,
			 gpgme_strerror(err));
	return false;
}

static bool system_failure(char *error, size_t cap, const char *what,
			   const char *path, int err)
{
	if (error && cap)
		snprintf(error, cap, "%s %s: %s", what, path, strerror(err));
	return false;
}

bool pass_gpd_gpg_harden(void)
{
	struct rlimit none = {0, 0};
	bool ok = prctl(PR_SET_DUMPABLE, 0, 0, 0, 0) == 0;

	return setrlimit(RLIMIT_CORE, &none) == 0 && ok;
}

/* ---- secret buffers ---- */

void pass_gpd_secret_free(pass_gpd_secret *secret)
{
	if (secret->data) {
		explicit_bzero(secret->data, secret->cap);
		if (secret->locked)
			munlock(secret->data, secret->cap);
		free(secret->data);
	}
	secret->data = NULL;
	secret->len = secret->cap = 0;
	secret->locked = false;
}

/* Moves the secret to a locked buffer of at least need bytes, wiping the
 * old one so that no copy is left behind by the growth. */
static bool secret_reserve(pass_gpd_secret *secret, size_t need)
{
	size_t cap = secret->cap ? secret->cap : SECRET_MIN;
	char *data;
	bool locked;

	if (need <= secret->cap)
		return true;
	while (cap < need) {
		if (cap > SIZE_MAX / 2)
			return false;
		cap *= 2;
	}
	data = calloc(1, cap);
	if (!data)
		return false;
	locked = mlock(data, cap) == 0;
	if (secret->data) {
		memcpy(data, secret->data, secret->len);
		explicit_bzero(secret->data, secret->cap);
		if (secret->locked)
			munlock(secret->data, secret->cap);
		free(secret->data);
	}
	secret->data = data;
	secret->cap = cap;
	secret->locked = locked;
	return true;
}

static ssize_t secret_write(void *handle, const void *buffer, size_t size)
{
	pass_gpd_secret *secret = handle;

	if (size > SIZE_MAX - secret->len - 1 ||
	    !secret_reserve(secret, secret->len + size + 1)) {
		errno = ENOMEM;
		return -1;
	}
	memcpy(secret->data + secret->len, buffer, size);
	secret->len += size;
	secret->data[secret->len] = '\0';
	return (ssize_t)size;
}

static ssize_t secret_read(void *handle, void *buffer, size_t size)
{
	(void)handle;
	(void)buffer;
	(void)size;
	errno = EBADF;
	return -1;
}

static struct gpgme_data_cbs secret_cbs = {secret_read, secret_write, NULL,
					   NULL};

/* ---- context ---- */

static gpgme_error_t passphrase(void *hook, const char *uid_hint,
				const char *info, int previous_was_bad, int fd)
{
	pass_gpd_gpg *g = hook;
	char *buffer = malloc(PASSPHRASE_MAX);
	gpgme_error_t err = 0;
	bool locked;

	if (!buffer)
		return gpg_error_from_syserror();
	locked = mlock(buffer, PASSPHRASE_MAX) == 0;
	buffer[0] = '\0';
	if (!g->ask(g->ask_data, uid_hint ? uid_hint : "", info ? info : "",
		    previous_was_bad != 0 || g->retrying, buffer,
		    PASSPHRASE_MAX)) {
		g->cancelled = true;
		err = gpg_error(GPG_ERR_CANCELED);
	} else {
		size_t len = strnlen(buffer, PASSPHRASE_MAX - 1);
		if (gpgme_io_writen(fd, buffer, len) != 0 ||
		    gpgme_io_writen(fd, "\n", 1) != 0)
			err = gpg_error_from_syserror();
	}
	explicit_bzero(buffer, PASSPHRASE_MAX);
	if (locked)
		munlock(buffer, PASSPHRASE_MAX);
	free(buffer);
	return err;
}

static gpgme_error_t set_mode(pass_gpd_gpg *g, pass_gpd_gpg_pinentry mode)
{
	gpgme_error_t err;

	if (mode == PASS_GPD_GPG_PINENTRY_INTERNAL) {
		err = gpgme_set_pinentry_mode(g->ctx,
					      GPGME_PINENTRY_MODE_LOOPBACK);
		if (!err)
			gpgme_set_passphrase_cb(g->ctx, passphrase, g);
	} else {
		err = gpgme_set_pinentry_mode(g->ctx,
					      GPGME_PINENTRY_MODE_DEFAULT);
		if (!err)
			gpgme_set_passphrase_cb(g->ctx, NULL, NULL);
	}
	if (!err)
		g->mode = mode;
	return err;
}

bool pass_gpd_gpg_init(pass_gpd_gpg *g, pass_gpd_gpg_pinentry mode,
		       pass_gpd_gpg_ask ask, void *data, char *error,
		       size_t cap)
{
	gpgme_error_t err;

	memset(g, 0, sizeof(*g));
	g->ask = ask;
	g->ask_data = data;
	if (mode == PASS_GPD_GPG_PINENTRY_INTERNAL && !ask)
		return failure(error, cap, "cannot use",
			       "the internal pinentry",
			       gpg_error(GPG_ERR_INV_VALUE));
	gpgme_check_version(NULL);
	err = gpgme_engine_check_version(GPGME_PROTOCOL_OpenPGP);
	if (!err)
		err = gpgme_new(&g->ctx);
	if (!err)
		err = gpgme_set_protocol(g->ctx, GPGME_PROTOCOL_OpenPGP);
	if (!err) {
		gpgme_set_armor(g->ctx, 0);
		err = set_mode(g, mode);
	}
	if (err) {
		pass_gpd_gpg_free(g);
		return failure(error, cap, "cannot start", "gpg", err);
	}
	return true;
}

void pass_gpd_gpg_free(pass_gpd_gpg *g)
{
	if (g->ctx)
		gpgme_release(g->ctx);
	g->ctx = NULL;
}

/* Whether err means that the agent does not allow the loopback pinentry
 * (no-allow-loopback-pinentry). */
static bool loopback_refused(gpgme_error_t err)
{
	switch (gpgme_err_code(err)) {
	case GPG_ERR_NOT_SUPPORTED:
	case GPG_ERR_FORBIDDEN:
	case GPG_ERR_NOT_ENABLED:
		return true;
	default:
		return false;
	}
}

/* Sends command to gpg-agent over its Assuan socket and stores its answer
 * (0 when it accepts) in *answer; false when the agent cannot be asked. */
static bool agent_transact(const char *command, gpgme_error_t *answer)
{
	const char *socket = gpgme_get_dirinfo("agent-socket");
	gpgme_error_t err;
	gpgme_ctx_t ctx;

	*answer = 0;
	if (!socket || gpgme_new(&ctx) != 0)
		return false;
	err = gpgme_set_protocol(ctx, GPGME_PROTOCOL_ASSUAN);
	if (!err)
		err = gpgme_ctx_set_engine_info(ctx, GPGME_PROTOCOL_ASSUAN,
						socket, NULL);
	if (!err)
		err = gpgme_op_assuan_transact_ext(
		    ctx, command, NULL, NULL, NULL, NULL, NULL, NULL, answer);
	gpgme_release(ctx);
	return !err;
}

/* Starts gpg-agent, which a listing of the secret keys needs. */
static void start_agent(pass_gpd_gpg *g)
{
	gpgme_key_t key = NULL;

	if (gpgme_op_keylist_start(g->ctx, NULL, 1) == 0) {
		gpgme_op_keylist_next(g->ctx, &key);
		gpgme_op_keylist_end(g->ctx);
	}
	if (key)
		gpgme_key_unref(key);
}

/*
 * The answer of gpg-agent to the loopback pinentry mode: 0 when it
 * accepts it or cannot be asked, else its error. The agent is started
 * when it does not run yet.
 */
static gpgme_error_t ask_agent_loopback(pass_gpd_gpg *g)
{
	static const char command[] = "OPTION pinentry-mode=loopback";
	gpgme_error_t answer;

	if (agent_transact(command, &answer))
		return answer;
	start_agent(g);
	return agent_transact(command, &answer) ? answer : 0;
}

bool pass_gpd_gpg_check_loopback(pass_gpd_gpg *g)
{
	if (g->mode != PASS_GPD_GPG_PINENTRY_INTERNAL || g->probed)
		return g->fell_back;
	g->probed = true;
	if (loopback_refused(ask_agent_loopback(g)) &&
	    !set_mode(g, PASS_GPD_GPG_PINENTRY_GPG))
		g->fell_back = true;
	return g->fell_back;
}

static gpgme_error_t decrypt_once(pass_gpd_gpg *g, int fd, pass_gpd_secret *out)
{
	gpgme_data_t cipher = NULL, plain = NULL;
	gpgme_error_t err;

	if (lseek(fd, 0, SEEK_SET) < 0)
		return gpg_error_from_syserror();
	err = gpgme_data_new_from_fd(&cipher, fd);
	if (!err)
		err = gpgme_data_new_from_cbs(&plain, &secret_cbs, out);
	if (!err)
		err = gpgme_op_decrypt(g->ctx, cipher, plain);
	gpgme_data_release(plain);
	gpgme_data_release(cipher);
	return err;
}

bool pass_gpd_gpg_decrypt(pass_gpd_gpg *g, const char *path,
			  pass_gpd_secret *out, char *error, size_t cap)
{
	gpgme_error_t err;
	int fd;

	memset(out, 0, sizeof(*out));
	g->cancelled = false;
	pass_gpd_gpg_check_loopback(g);
	fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return system_failure(error, cap, "cannot open", path, errno);
	if (!secret_reserve(out, SECRET_MIN)) {
		close(fd);
		return system_failure(error, cap, "cannot decrypt", path,
				      ENOMEM);
	}
	err = decrypt_once(g, fd, out);
	/* gpg-agent does not ask again in loopback mode: retry like its own
	 * pinentry does, telling the hook that the passphrase was wrong. */
	for (int i = 1; i < PASSPHRASE_TRIES && err &&
			g->mode == PASS_GPD_GPG_PINENTRY_INTERNAL &&
			gpgme_err_code(err) == GPG_ERR_BAD_PASSPHRASE;
	     i++) {
		explicit_bzero(out->data, out->cap);
		out->len = 0;
		g->retrying = true;
		err = decrypt_once(g, fd, out);
	}
	g->retrying = false;
	if (err && g->mode == PASS_GPD_GPG_PINENTRY_INTERNAL && !g->cancelled &&
	    loopback_refused(err)) {
		pass_gpd_secret_free(out);
		err = set_mode(g, PASS_GPD_GPG_PINENTRY_GPG);
		if (!err) {
			g->fell_back = true;
			err = secret_reserve(out, SECRET_MIN)
				  ? decrypt_once(g, fd, out)
				  : gpg_error(GPG_ERR_ENOMEM);
		}
	}
	close(fd);
	if (err) {
		pass_gpd_secret_free(out);
		if (g->cancelled)
			err = gpg_error(GPG_ERR_CANCELED);
		return failure(error, cap, "cannot decrypt", path, err);
	}
	return true;
}

/* The first secret key matching key that can sign, in *out. */
static gpgme_error_t signing_key(pass_gpd_gpg *g, const char *key,
				 gpgme_key_t *out)
{
	gpgme_key_t k = NULL;
	gpgme_error_t err = gpgme_op_keylist_start(g->ctx, key, 1);

	*out = NULL;
	while (!err && !*out) {
		err = gpgme_op_keylist_next(g->ctx, &k);
		if (err)
			break;
		if (k->can_sign && !k->revoked && !k->expired && !k->disabled &&
		    !k->invalid)
			*out = k;
		else
			gpgme_key_unref(k);
	}
	gpgme_op_keylist_end(g->ctx);
	if (*out)
		return 0;
	return !err || gpgme_err_code(err) == GPG_ERR_EOF
		   ? gpg_error(GPG_ERR_NO_SECKEY)
		   : err;
}

static gpgme_error_t sign_once(pass_gpd_gpg *g, const char *data, size_t len,
			       gpgme_data_t *sig)
{
	gpgme_data_t plain = NULL;
	gpgme_error_t err;

	gpgme_data_release(*sig);
	*sig = NULL;
	err = gpgme_data_new_from_mem(&plain, data, len, 0);
	if (!err)
		err = gpgme_data_new(sig);
	if (!err)
		err = gpgme_op_sign(g->ctx, plain, *sig, GPGME_SIG_MODE_DETACH);
	gpgme_data_release(plain);
	return err;
}

/* Moves the signature to a malloc()ed, NUL-terminated string. */
static gpgme_error_t take_signature(gpgme_data_t sig, char **out)
{
	size_t n = 0;
	char *mem = gpgme_data_release_and_get_mem(sig, &n);

	if (!mem)
		return gpg_error(GPG_ERR_ENOMEM);
	*out = malloc(n + 1);
	if (*out) {
		memcpy(*out, mem, n);
		(*out)[n] = '\0';
	}
	gpgme_free(mem);
	return *out ? 0 : gpg_error(GPG_ERR_ENOMEM);
}

bool pass_gpd_gpg_sign(pass_gpd_gpg *g, const char *key, const char *data,
		       size_t len, char **out, char *error, size_t cap)
{
	gpgme_data_t sig = NULL;
	gpgme_key_t signer;
	gpgme_error_t err;

	*out = NULL;
	g->cancelled = false;
	pass_gpd_gpg_check_loopback(g);
	err = signing_key(g, key, &signer);
	if (err)
		return failure(error, cap, "no secret key for", key, err);
	gpgme_signers_clear(g->ctx);
	err = gpgme_signers_add(g->ctx, signer);
	gpgme_key_unref(signer);
	bool agent = g->mode == PASS_GPD_GPG_PINENTRY_GPG && g->suspend;
	if (agent)
		g->suspend(g->suspend_data, true);
	gpgme_set_armor(g->ctx, 1);
	if (!err)
		err = sign_once(g, data, len, &sig);
	/* Asked again on a wrong passphrase, like a decryption. */
	for (int i = 1; i < PASSPHRASE_TRIES && err &&
			g->mode == PASS_GPD_GPG_PINENTRY_INTERNAL &&
			gpgme_err_code(err) == GPG_ERR_BAD_PASSPHRASE;
	     i++) {
		g->retrying = true;
		err = sign_once(g, data, len, &sig);
	}
	g->retrying = false;
	gpgme_set_armor(g->ctx, 0);
	gpgme_signers_clear(g->ctx);
	if (agent)
		g->suspend(g->suspend_data, false);
	if (!err) {
		err = take_signature(sig, out);
		sig = NULL;
	}
	gpgme_data_release(sig);
	if (err) {
		if (g->cancelled)
			err = gpg_error(GPG_ERR_CANCELED);
		return failure(error, cap, "cannot sign with", key, err);
	}
	return true;
}

static void release_keys(gpgme_key_t *keys, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		if (keys[i])
			gpgme_key_unref(keys[i]);
	}
	free((void *)keys);
}

/* The temporary file ".<name>.XXXXXX" next to path, hidden from the
 * listing of the store. */
static bool temporary(const char *path, char *out, size_t cap)
{
	const char *slash = strrchr(path, '/');
	int n = slash ? snprintf(out, cap, "%.*s/.%s.XXXXXX",
				 (int)(slash - path), path, slash + 1)
		      : snprintf(out, cap, ".%s.XXXXXX", path);

	return n >= 0 && (size_t)n < cap;
}

static bool sync_folder(const char *path)
{
	const char *slash = strrchr(path, '/');
	char folder[4096];
	int fd, n;
	bool ok;

	if (slash == path)
		n = snprintf(folder, sizeof(folder), "/");
	else if (slash)
		n = snprintf(folder, sizeof(folder), "%.*s",
			     (int)(slash - path), path);
	else
		n = snprintf(folder, sizeof(folder), ".");
	if (n < 0 || (size_t)n >= sizeof(folder))
		return false;
	fd = open(folder, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (fd < 0)
		return false;
	ok = fsync(fd) == 0;
	close(fd);
	return ok;
}

/* Like pass: trust the recipients, no default recipient, no compression. */
static const gpgme_encrypt_flags_t encrypt_flags =
    (gpgme_encrypt_flags_t)((unsigned)GPGME_ENCRYPT_ALWAYS_TRUST |
			    (unsigned)GPGME_ENCRYPT_NO_ENCRYPT_TO |
			    (unsigned)GPGME_ENCRYPT_NO_COMPRESS);

static gpgme_error_t encrypt_to(pass_gpd_gpg *g, gpgme_key_t *keys,
				const char *data, size_t len, int fd)
{
	gpgme_data_t plain = NULL, cipher = NULL;
	gpgme_error_t err;

	err = gpgme_data_new_from_mem(&plain, data, len, 0);
	if (!err)
		err = gpgme_data_new_from_fd(&cipher, fd);
	if (!err)
		err = gpgme_op_encrypt(g->ctx, keys, encrypt_flags, plain,
				       cipher);
	gpgme_data_release(cipher);
	gpgme_data_release(plain);
	return err;
}

bool pass_gpd_gpg_encrypt(pass_gpd_gpg *g, const char *const *recipients,
			  size_t n, const char *data, size_t len,
			  const char *path, char *error, size_t cap)
{
	char tmp[4096];
	gpgme_key_t *keys;
	gpgme_error_t err;
	int fd;

	if (n == 0)
		return failure(error, cap, "cannot encrypt", path,
			       gpg_error(GPG_ERR_NO_PUBKEY));
	keys = (gpgme_key_t *)calloc(n + 1, sizeof(*keys));
	if (!keys)
		return system_failure(error, cap, "cannot encrypt", path,
				      ENOMEM);
	for (size_t i = 0; i < n; i++) {
		err = gpgme_get_key(g->ctx, recipients[i], &keys[i], 0);
		if (err) {
			release_keys(keys, n);
			if (gpgme_err_code(err) == GPG_ERR_EOF)
				err = gpg_error(GPG_ERR_NO_PUBKEY);
			return failure(error, cap, "unknown recipient",
				       recipients[i], err);
		}
	}
	if (!temporary(path, tmp, sizeof(tmp))) {
		release_keys(keys, n);
		return system_failure(error, cap, "cannot encrypt", path,
				      ENAMETOOLONG);
	}
	fd = mkstemp(tmp);
	if (fd < 0) {
		int e = errno;
		release_keys(keys, n);
		return system_failure(error, cap, "cannot create", tmp, e);
	}
	err = fchmod(fd, 0600) == 0 ? encrypt_to(g, keys, data, len, fd)
				    : gpg_error_from_syserror();
	release_keys(keys, n);
	if (!err && fsync(fd) != 0)
		err = gpg_error_from_syserror();
	if (close(fd) != 0 && !err)
		err = gpg_error_from_syserror();
	if (!err && rename(tmp, path) != 0)
		err = gpg_error_from_syserror();
	if (err) {
		unlink(tmp);
		return failure(error, cap, "cannot encrypt", path, err);
	}
	if (!sync_folder(path))
		return system_failure(error, cap, "cannot sync the folder of",
				      path, errno);
	return true;
}
