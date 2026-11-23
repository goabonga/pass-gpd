/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Chris <goabonga@pm.me> */

#include "vault.h"

#include "config.h"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static bool failure(char *error, size_t cap, const char *what, const char *path,
		    int err)
{
	if (error && cap)
		snprintf(error, cap, "%s %s: %s", what, path, strerror(err));
	return false;
}

/* Creates dir and its missing parents, mode 0700. */
static bool make_folders(const char *dir, char *error, size_t cap)
{
	char path[PASS_GPD_STORE_PATH_MAX];
	size_t n = strlen(dir);

	if (n == 0 || n >= sizeof(path))
		return failure(error, cap, "cannot create", dir, ENAMETOOLONG);
	memcpy(path, dir, n + 1);
	for (size_t i = 1; i <= n; i++) {
		if (path[i] != '/' && path[i] != '\0')
			continue;
		char c = path[i];
		path[i] = '\0';
		if (mkdir(path, 0700) != 0 && errno != EEXIST)
			return failure(error, cap, "cannot create", path,
				       errno);
		path[i] = c;
	}
	struct stat st;
	if (stat(dir, &st) != 0 || !S_ISDIR(st.st_mode))
		return failure(error, cap, "cannot create", dir, ENOTDIR);
	return true;
}

bool pass_gpd_vault_create(const char *dir, const char *const *ids, size_t n,
			   bool git, char *error, size_t cap)
{
	char path[PASS_GPD_STORE_PATH_MAX + 16];
	int fd;

	if (n == 0) {
		snprintf(error, cap, "no GPG id");
		return false;
	}
	for (size_t i = 0; i < n; i++)
		if (!ids[i][0] || strpbrk(ids[i], "\n\r")) {
			snprintf(error, cap, "invalid GPG id");
			return false;
		}
	if ((size_t)snprintf(path, sizeof(path), "%s/.gpg-id", dir) >=
	    sizeof(path))
		return failure(error, cap, "cannot create", dir, ENAMETOOLONG);
	if (!make_folders(dir, error, cap))
		return false;
	fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
	if (fd < 0 && errno == EEXIST) {
		snprintf(error, cap,
			 "%s already exists: the store is initialised", path);
		return false;
	}
	if (fd < 0)
		return failure(error, cap, "cannot create", path, errno);
	FILE *f = fdopen(fd, "w");
	bool ok = f != NULL;
	for (size_t i = 0; ok && i < n; i++)
		ok = fprintf(f, "%s\n", ids[i]) >= 0;
	if (f)
		ok = fclose(f) == 0 && ok;
	else
		close(fd);
	if (!ok)
		return failure(error, cap, "cannot write", path, errno);
	if (!git || pass_gpd_git_is_repo(dir))
		return true;
	/* The commits are signed, when git asks for it, with the pinentry
	 * of gpg-agent: there is no interface yet. */
	pass_gpd_gpg gpg;
	bool has_gpg = pass_gpd_gpg_init(&gpg, PASS_GPD_GPG_PINENTRY_GPG, NULL,
					 NULL, NULL, 0);
	ok = pass_gpd_git_init(dir, has_gpg ? &gpg : NULL, error, cap);
	if (has_gpg)
		pass_gpd_gpg_free(&gpg);
	return ok;
}

int pass_gpd_vault_init_command(int argc, char **argv, FILE *out, FILE *err)
{
	pass_gpd_config config;
	pass_gpd_store store = {0};
	char error[1024];

	if (argc < 1) {
		fputs("Usage: pass-gpd --init GPG-ID...\n", err);
		return 2;
	}
	if (!pass_gpd_config_load(&config, error, sizeof(error))) {
		fprintf(err, "pass-gpd: %s\n", error);
		return 1;
	}
	/* Only the path is wanted: the folder may not exist yet. */
	pass_gpd_store_open(&store, error, sizeof(error));
	if (!store.dir[0]) {
		fprintf(err, "pass-gpd: %s\n", error);
		return 1;
	}
	if (!pass_gpd_vault_create(store.dir, (const char *const *)argv,
				   (size_t)argc, config.git_enabled, error,
				   sizeof(error))) {
		fprintf(err, "pass-gpd: %s\n", error);
		return 1;
	}
	fprintf(out, "Password store initialized for ");
	for (int i = 0; i < argc; i++)
		fprintf(out, "%s%s", i ? ", " : "", argv[i]);
	fprintf(out, "\n");
	return 0;
}

/* Whether path (relative to dir) is on disk or tracked by git. */
static bool known(const char *dir, const char *path)
{
	char full[2 * PASS_GPD_STORE_PATH_MAX];
	struct stat st;
	int len = snprintf(full, sizeof(full), "%s/%s", dir, path);

	if (len < 0 || (size_t)len >= sizeof(full) || lstat(full, &st) == 0)
		return true;
	return pass_gpd_git_tracked(dir, path);
}

bool pass_gpd_vault_commit(const pass_gpd_vault *v, const char *const *paths,
			   size_t n, pass_gpd_git_change change,
			   const char *name, const char *to, char *error,
			   size_t cap)
{
	char message[2 * PASS_GPD_STORE_PATH_MAX];

	if (!v->git)
		return true;
	if (!pass_gpd_git_message(message, sizeof(message), change, name, to)) {
		snprintf(error, cap, "cannot word the commit of %s", name);
		return false;
	}
	/* A path neither on disk nor in the index cannot be staged: an
	 * entry removed or renamed before git ever tracked it. */
	const char *kept[2];
	size_t count = 0;
	for (size_t i = 0; i < n && count < 2; i++)
		if (known(v->store->dir, paths[i]))
			kept[count++] = paths[i];
	if (n <= 2) {
		if (!count)
			return true;
		paths = kept;
		n = count;
	}
	return pass_gpd_git_commit(v->store->dir, paths, n, message, v->gpg,
				   error, cap);
}

/* The recipients of the entry name, as a list. */
static bool recipients(const pass_gpd_vault *v, const char *name,
		       pass_gpd_store_list *out, char *error, size_t cap)
{
	if (!pass_gpd_store_recipients(v->store, name, out, NULL, 0, error,
				       cap))
		return false;
	if (out->count)
		return true;
	pass_gpd_store_list_free(out);
	snprintf(error, cap,
		 "no GPG id for %s: create the store with "
		 "pass-gpd --init",
		 name);
	return false;
}

static int compare(const void *a, const void *b)
{
	return strcmp(*(const char *const *)a, *(const char *const *)b);
}

/* Whether two lists hold the same ids, in any order. */
static bool same(pass_gpd_store_list *a, pass_gpd_store_list *b)
{
	if (a->count != b->count)
		return false;
	qsort((void *)a->items, a->count, sizeof(*a->items), compare);
	qsort((void *)b->items, b->count, sizeof(*b->items), compare);
	for (size_t i = 0; i < a->count; i++)
		if (strcmp(a->items[i], b->items[i]) != 0)
			return false;
	return true;
}

/* "<name>.gpg", relative to the store. */
static bool relative(const char *name, char *out, size_t cap)
{
	return (size_t)snprintf(out, cap, "%s.gpg", name) < cap;
}

static bool encrypt(const pass_gpd_vault *v, const char *name,
		    const pass_gpd_store_list *to, const char *text, size_t len,
		    char *error, size_t cap)
{
	char path[PASS_GPD_STORE_PATH_MAX];

	if (!pass_gpd_store_path(v->store, name, path, sizeof(path))) {
		snprintf(error, cap, "invalid entry name: %s", name);
		return false;
	}
	return pass_gpd_store_make_parents(v->store, name, error, cap) &&
	       pass_gpd_gpg_encrypt(v->gpg, (const char *const *)to->items,
				    to->count, text, len, path, error, cap);
}

bool pass_gpd_vault_write(const pass_gpd_vault *v, const char *name,
			  const char *text, size_t len,
			  pass_gpd_git_change change, char *error, size_t cap)
{
	pass_gpd_store_list to;
	char file[PASS_GPD_STORE_PATH_MAX + 8];
	const char *paths[] = {file};

	if (!pass_gpd_store_valid_name(name) ||
	    !relative(name, file, sizeof(file))) {
		snprintf(error, cap, "invalid entry name: %s", name);
		return false;
	}
	if (!recipients(v, name, &to, error, cap))
		return false;
	bool ok = encrypt(v, name, &to, text, len, error, cap);
	pass_gpd_store_list_free(&to);
	return ok && pass_gpd_vault_commit(v, paths, 1, change, name, NULL,
					   error, cap);
}

bool pass_gpd_vault_remove(const pass_gpd_vault *v, const char *name,
			   char *error, size_t cap)
{
	char file[PASS_GPD_STORE_PATH_MAX + 8];
	const char *paths[] = {file};

	if (!relative(name, file, sizeof(file))) {
		snprintf(error, cap, "invalid entry name: %s", name);
		return false;
	}
	return pass_gpd_store_remove(v->store, name, error, cap) &&
	       pass_gpd_vault_commit(v, paths, 1, PASS_GPD_GIT_REMOVE, name,
				     NULL, error, cap);
}

bool pass_gpd_vault_exists(const pass_gpd_vault *v, const char *name)
{
	char path[PASS_GPD_STORE_PATH_MAX];

	return pass_gpd_store_path(v->store, name, path, sizeof(path)) &&
	       access(path, F_OK) == 0;
}

bool pass_gpd_vault_move(const pass_gpd_vault *v, const char *from,
			 const char *to, bool force, char *error, size_t cap)
{
	pass_gpd_store_list old_ids, new_ids;
	pass_gpd_secret text = {0};
	char src[PASS_GPD_STORE_PATH_MAX + 8], dst[PASS_GPD_STORE_PATH_MAX + 8];
	const char *paths[] = {src, dst};
	bool ok;

	if (!pass_gpd_store_valid_name(to) ||
	    !relative(from, src, sizeof(src)) ||
	    !relative(to, dst, sizeof(dst))) {
		snprintf(error, cap, "invalid entry name: %s", to);
		return false;
	}
	if (!force && pass_gpd_vault_exists(v, to)) {
		snprintf(error, cap, "%s already exists", to);
		return false;
	}
	if (!recipients(v, from, &old_ids, error, cap))
		return false;
	if (!recipients(v, to, &new_ids, error, cap)) {
		pass_gpd_store_list_free(&old_ids);
		return false;
	}
	bool reencrypt = !same(&old_ids, &new_ids);
	ok = true;
	if (reencrypt) {
		/* Decrypted before anything moves: a cancel changes nothing. */
		char path[PASS_GPD_STORE_PATH_MAX];
		ok = pass_gpd_store_path(v->store, from, path, sizeof(path));
		if (ok && v->decrypt)
			ok = v->decrypt(v->data, path, &text, error, cap);
		else if (ok)
			ok = pass_gpd_gpg_decrypt(v->gpg, path, &text, error,
						  cap);
	}
	ok = ok && pass_gpd_store_move(v->store, from, to, force, error, cap);
	if (ok && reencrypt)
		ok = encrypt(v, to, &new_ids, text.data, text.len, error, cap);
	pass_gpd_secret_free(&text);
	pass_gpd_store_list_free(&old_ids);
	pass_gpd_store_list_free(&new_ids);
	return ok && pass_gpd_vault_commit(v, paths, 2, PASS_GPD_GIT_RENAME,
					   from, to, error, cap);
}
