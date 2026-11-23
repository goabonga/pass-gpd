/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Chris <goabonga@pm.me> */

#include "vault.h"

#include "config.h"

#include <errno.h>
#include <fcntl.h>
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
	return pass_gpd_git_commit(v->store->dir, paths, n, message, v->gpg,
				   error, cap);
}
