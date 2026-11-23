/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Chris <goabonga@pm.me> */

/*
 * Unit tests of the changes of the store, in a temporary folder whose git
 * repositories ignore the global and system configurations and never
 * sign.
 */

#include "vault.h"

#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <git2.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

static int failures;

#define CHECK(cond)                                                            \
	do {                                                                   \
		if (!(cond)) {                                                 \
			fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, \
				__LINE__, #cond);                              \
			failures++;                                            \
		}                                                              \
	} while (0)

static char root[] = "/tmp/pass-gpd-vault-XXXXXX";

static int remove_entry(const char *path, const struct stat *st, int flag,
			struct FTW *ftw)
{
	(void)st;
	(void)flag;
	(void)ftw;
	return remove(path);
}

static const char *read_text(const char *path)
{
	static char text[4096];
	FILE *f = fopen(path, "r");
	size_t n = 0;

	text[0] = '\0';
	if (f) {
		n = fread(text, 1, sizeof(text) - 1, f);
		fclose(f);
	}
	text[n] = '\0';
	return text;
}

static void write_text(const char *path, const char *text)
{
	FILE *f = fopen(path, "w");

	CHECK(f != NULL);
	if (!f)
		return;
	fputs(text, f);
	fclose(f);
}

/* The subjects of the commits of the repository dir, newest first. */
static const char *subjects(const char *dir)
{
	static char out[4096];
	git_repository *repo = NULL;
	git_revwalk *walk = NULL;
	git_oid id;
	size_t len = 0;

	out[0] = '\0';
	git_libgit2_init();
	if (git_repository_open(&repo, dir) == 0 &&
	    git_revwalk_new(&walk, repo) == 0 &&
	    git_revwalk_push_head(walk) == 0)
		while (git_revwalk_next(&id, walk) == 0 && len < sizeof(out)) {
			git_commit *c = NULL;
			if (git_commit_lookup(&c, repo, &id) == 0)
				len += (size_t)snprintf(
				    out + len, sizeof(out) - len, "%s\n",
				    git_commit_summary(c));
			git_commit_free(c);
		}
	git_revwalk_free(walk);
	git_repository_free(repo);
	git_libgit2_shutdown();
	return out;
}

static void test_create(void)
{
	char dir[128], path[160], error[512] = "";
	const char *ids[] = {"alice@example.org", "0123ABCD"};

	snprintf(dir, sizeof(dir), "%s/new/store", root);
	CHECK(pass_gpd_vault_create(dir, ids, 2, true, error, sizeof(error)));
	snprintf(path, sizeof(path), "%s/.gpg-id", dir);
	CHECK(strcmp(read_text(path), "alice@example.org\n0123ABCD\n") == 0);
	struct stat st;
	CHECK(stat(dir, &st) == 0 && (st.st_mode & 0777U) == 0700U);
	CHECK(pass_gpd_git_is_repo(dir));
	CHECK(strstr(subjects(dir),
		     "Add current contents of password store.") != NULL);
	/* An initialised store is refused: its entries would need
	 * re-encrypting. */
	CHECK(!pass_gpd_vault_create(dir, ids, 1, true, error, sizeof(error)));
	CHECK(strstr(error, "already exists") != NULL);
	CHECK(strcmp(read_text(path), "alice@example.org\n0123ABCD\n") == 0);
}

static void test_create_without_git(void)
{
	char dir[128], error[512] = "";
	const char *ids[] = {"alice@example.org"};
	const char *bad[] = {"a\nb"};
	const char *empty[] = {""};

	snprintf(dir, sizeof(dir), "%s/plain", root);
	CHECK(pass_gpd_vault_create(dir, ids, 1, false, error, sizeof(error)));
	CHECK(!pass_gpd_git_is_repo(dir));
	CHECK(!pass_gpd_vault_create(dir, ids, 0, false, error, sizeof(error)));
	CHECK(strstr(error, "no GPG id") != NULL);
	snprintf(dir, sizeof(dir), "%s/bad", root);
	CHECK(!pass_gpd_vault_create(dir, bad, 1, false, error, sizeof(error)));
	CHECK(
	    !pass_gpd_vault_create(dir, empty, 1, false, error, sizeof(error)));
	CHECK(access(dir, F_OK) != 0);
	/* A file in the way of the folder. */
	snprintf(dir, sizeof(dir), "%s/file", root);
	write_text(dir, "");
	CHECK(!pass_gpd_vault_create(dir, ids, 1, false, error, sizeof(error)));
}

/* Runs the --init command with args; its status, output in out. */
static int init_command(int argc, char **argv, char *out, size_t cap)
{
	char *text = NULL, *errors = NULL;
	size_t text_len = 0, errors_len = 0;
	FILE *o = open_memstream(&text, &text_len);
	FILE *e = open_memstream(&errors, &errors_len);
	int status = -1;

	if (o && e)
		status = pass_gpd_vault_init_command(argc, argv, o, e);
	if (o)
		fclose(o);
	if (e)
		fclose(e);
	snprintf(out, cap, "%s%s", text ? text : "", errors ? errors : "");
	free(text);
	free(errors);
	return status;
}

static void test_init_command(void)
{
	char dir[128], config[128], out[1024];
	char a[] = "alice@example.org", b[] = "bob@example.org";
	char *argv[] = {a, b};

	snprintf(dir, sizeof(dir), "%s/command", root);
	snprintf(config, sizeof(config), "%s/config", root);
	setenv("PASSWORD_STORE_DIR", dir, 1);
	setenv("XDG_CONFIG_HOME", config, 1);
	CHECK(init_command(2, argv, out, sizeof(out)) == 0);
	CHECK(strcmp(out, "Password store initialized for alice@example.org, "
			  "bob@example.org\n") == 0);
	CHECK(pass_gpd_git_is_repo(dir));
	CHECK(init_command(1, argv, out, sizeof(out)) == 1);
	CHECK(strstr(out, "already exists") != NULL);
	CHECK(init_command(0, argv, out, sizeof(out)) == 2);
	CHECK(strstr(out, "Usage: pass-gpd --init GPG-ID...") != NULL);

	/* [git] enabled = false: no repository. */
	char folder[160], file[192];
	snprintf(folder, sizeof(folder), "%s/pass-gpd", config);
	snprintf(file, sizeof(file), "%s/config.toml", folder);
	mkdir(config, 0700);
	mkdir(folder, 0700);
	write_text(file, "[git]\nenabled = false\n");
	snprintf(dir, sizeof(dir), "%s/nogit", root);
	setenv("PASSWORD_STORE_DIR", dir, 1);
	CHECK(init_command(1, argv, out, sizeof(out)) == 0);
	CHECK(access(dir, F_OK) == 0 && !pass_gpd_git_is_repo(dir));
	/* An invalid configuration stops it. */
	write_text(file, "[git]\nenabled = 1\n");
	snprintf(dir, sizeof(dir), "%s/never", root);
	setenv("PASSWORD_STORE_DIR", dir, 1);
	CHECK(init_command(1, argv, out, sizeof(out)) == 1);
	CHECK(strstr(out, "enabled: expected true or false") != NULL);
	CHECK(access(dir, F_OK) != 0);
	unlink(file);
}

static void test_commit(void)
{
	char dir[128], path[160], error[512] = "";
	const char *ids[] = {"alice@example.org"};
	const char *paths[] = {"site.gpg"};
	pass_gpd_store store;
	pass_gpd_vault v = {.store = &store, .git = true, .data = NULL};

	snprintf(dir, sizeof(dir), "%s/commits", root);
	CHECK(pass_gpd_vault_create(dir, ids, 1, true, error, sizeof(error)));
	snprintf(store.dir, sizeof(store.dir), "%s", dir);
	snprintf(path, sizeof(path), "%s/site.gpg", dir);
	write_text(path, "cipher");
	CHECK(pass_gpd_vault_commit(&v, paths, 1, PASS_GPD_GIT_ADD_GIVEN,
				    "site", NULL, error, sizeof(error)));
	CHECK(strncmp(subjects(dir), "Add given password for site to store.\n",
		      38) == 0);
	/* Without git, nothing is committed. */
	v.git = false;
	write_text(path, "changed");
	CHECK(pass_gpd_vault_commit(&v, paths, 1, PASS_GPD_GIT_EDIT, "site",
				    NULL, error, sizeof(error)));
	CHECK(strncmp(subjects(dir), "Add given", 9) == 0);
}

/* Runs argv, its output (up to cap bytes) in out when not NULL; true on
 * exit 0. */
static bool run(const char *const *argv, char *out, size_t cap)
{
	posix_spawn_file_actions_t actions;
	int p[2], status = 0;
	pid_t pid;

	if (pipe(p) != 0)
		return false;
	posix_spawn_file_actions_init(&actions);
	posix_spawn_file_actions_addopen(&actions, 0, "/dev/null", O_RDONLY, 0);
	posix_spawn_file_actions_adddup2(&actions, p[1], 1);
	posix_spawn_file_actions_addopen(&actions, 2, "/dev/null", O_WRONLY, 0);
	int err = posix_spawnp(&pid, argv[0], &actions, NULL,
			       (char *const *)argv, environ);
	posix_spawn_file_actions_destroy(&actions);
	close(p[1]);
	size_t n = 0;
	ssize_t got;
	while (err == 0 && out && n + 1 < cap &&
	       (got = read(p[0], out + n, cap - 1 - n)) > 0)
		n += (size_t)got;
	if (out && cap)
		out[n] = '\0';
	close(p[0]);
	if (err != 0)
		return false;
	while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
		;
	return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

static char gnupg[96];

static bool make_key(const char *uid)
{
	const char *argv[] = {
	    "gpg",	"--batch",	"--quiet", "--pinentry-mode",
	    "loopback", "--passphrase", "",	   "--quick-gen-key",
	    uid,	"default",	"default", "never",
	    NULL};
	return run(argv, NULL, 0);
}

/* The long key id of the encryption subkey of uid. */
static void subkey(const char *uid, char *out, size_t cap)
{
	char listing[8192];
	const char *argv[] = {"gpg",	     "--batch", "--with-colons",
			      "--list-keys", uid,	NULL};

	out[0] = '\0';
	if (!run(argv, listing, sizeof(listing)))
		return;
	char *line = strstr(listing, "\nsub:");
	/* sub:u:255:18:KEYID:... the fifth field */
	for (int field = 0; line && field < 4; field++)
		line = strchr(line + 1, ':');
	if (line)
		snprintf(out, cap, "%.16s", line + 1);
}

/* Whether the file path is encrypted for uid. */
static bool encrypted_for(const char *path, const char *uid)
{
	char packets[8192], id[32];
	const char *argv[] = {
	    "gpg", "--batch", "--list-packets", "--pinentry-mode", "cancel",
	    path,  NULL};

	subkey(uid, id, sizeof(id));
	run(argv, packets, sizeof(packets));
	return id[0] && strstr(packets, id) != NULL;
}

static bool decrypts_to(pass_gpd_gpg *g, const char *path, const char *text)
{
	pass_gpd_secret s;
	char error[512];
	bool ok = pass_gpd_gpg_decrypt(g, path, &s, error, sizeof(error)) &&
		  s.len == strlen(text) && memcmp(s.data, text, s.len) == 0;

	pass_gpd_secret_free(&s);
	return ok;
}

static void test_changes(void)
{
	char dir[128], path[192], error[512] = "";
	const char *a[] = {"a@example.org"};
	pass_gpd_store store;
	pass_gpd_gpg g;
	pass_gpd_vault v = {.store = &store, .gpg = &g, .git = true};

	snprintf(dir, sizeof(dir), "%s/changes", root);
	CHECK(pass_gpd_vault_create(dir, a, 1, true, error, sizeof(error)));
	snprintf(store.dir, sizeof(store.dir), "%s", dir);
	CHECK(pass_gpd_gpg_init(&g, PASS_GPD_GPG_PINENTRY_GPG, NULL, NULL,
				error, sizeof(error)));
	/* bob/ is encrypted for b. */
	snprintf(path, sizeof(path), "%s/bob", dir);
	mkdir(path, 0700);
	snprintf(path, sizeof(path), "%s/bob/.gpg-id", dir);
	write_text(path, "b@example.org\n");

	CHECK(pass_gpd_vault_write(&v, "web/site", "pw\nlogin: me\n", 13,
				   PASS_GPD_GIT_ADD_GIVEN, error,
				   sizeof(error)));
	snprintf(path, sizeof(path), "%s/web/site.gpg", dir);
	CHECK(decrypts_to(&g, path, "pw\nlogin: me\n"));
	CHECK(encrypted_for(path, "a@example.org"));
	CHECK(strncmp(subjects(dir),
		      "Add given password for web/site to store.", 41) == 0);
	CHECK(pass_gpd_vault_exists(&v, "web/site"));
	CHECK(!pass_gpd_vault_exists(&v, "web/none"));
	CHECK(!pass_gpd_vault_write(&v, "../out", "x", 1, PASS_GPD_GIT_EDIT,
				    error, sizeof(error)));

	/* Same recipients: moved as it is. */
	CHECK(pass_gpd_vault_move(&v, "web/site", "site", false, error,
				  sizeof(error)));
	CHECK(strncmp(subjects(dir), "Rename web/site to site.", 24) == 0);
	snprintf(path, sizeof(path), "%s/web", dir);
	CHECK(access(path, F_OK) != 0); /* the empty folder went */
	/* Into bob/: re-encrypted for b, like pass mv. */
	CHECK(pass_gpd_vault_move(&v, "site", "bob/site", false, error,
				  sizeof(error)));
	snprintf(path, sizeof(path), "%s/bob/site.gpg", dir);
	CHECK(encrypted_for(path, "b@example.org"));
	CHECK(!encrypted_for(path, "a@example.org"));
	CHECK(decrypts_to(&g, path, "pw\nlogin: me\n"));
	CHECK(strncmp(subjects(dir), "Rename site to bob/site.", 24) == 0);

	/* An existing name is replaced only with force. */
	CHECK(pass_gpd_vault_write(&v, "other", "x\n", 2,
				   PASS_GPD_GIT_ADD_GENERATED, error,
				   sizeof(error)));
	CHECK(strncmp(subjects(dir), "Add generated password for other.", 33) ==
	      0);
	CHECK(!pass_gpd_vault_move(&v, "other", "bob/site", false, error,
				   sizeof(error)));
	CHECK(strstr(error, "already exists") != NULL);
	CHECK(pass_gpd_vault_move(&v, "other", "bob/site", true, error,
				  sizeof(error)));
	CHECK(decrypts_to(&g, path, "x\n"));

	CHECK(pass_gpd_vault_write(&v, "bob/site", "y\n", 2, PASS_GPD_GIT_EDIT,
				   error, sizeof(error)));
	CHECK(strncmp(subjects(dir),
		      "Edit password for bob/site using pass-gpd.", 42) == 0);
	CHECK(pass_gpd_vault_remove(&v, "bob/site", error, sizeof(error)));
	CHECK(access(path, F_OK) != 0);
	CHECK(strncmp(subjects(dir), "Remove bob/site from store.", 27) == 0);
	CHECK(!pass_gpd_vault_remove(&v, "bob/site", error, sizeof(error)));

	/* An entry git never tracked is removed, and renamed, all the same. */
	snprintf(path, sizeof(path), "%s/loose.gpg", dir);
	write_text(path, "not encrypted, never committed");
	CHECK(pass_gpd_vault_move(&v, "loose", "kept", false, error,
				  sizeof(error)));
	CHECK(strncmp(subjects(dir), "Rename loose to kept.", 21) == 0);
	snprintf(path, sizeof(path), "%s/stray.gpg", dir);
	write_text(path, "never committed");
	CHECK(pass_gpd_vault_remove(&v, "stray", error, sizeof(error)));
	CHECK(access(path, F_OK) != 0);
	CHECK(strncmp(subjects(dir), "Rename loose to kept.", 21) == 0);
	pass_gpd_gpg_free(&g);
}

static void test_no_recipient(void)
{
	char dir[128], error[512] = "";
	pass_gpd_store store;
	pass_gpd_gpg g;
	pass_gpd_vault v = {.store = &store, .gpg = &g};

	snprintf(dir, sizeof(dir), "%s/empty", root);
	mkdir(dir, 0700);
	snprintf(store.dir, sizeof(store.dir), "%s", dir);
	CHECK(pass_gpd_gpg_init(&g, PASS_GPD_GPG_PINENTRY_GPG, NULL, NULL,
				error, sizeof(error)));
	CHECK(!pass_gpd_vault_write(&v, "x", "x", 1, PASS_GPD_GIT_ADD_GIVEN,
				    error, sizeof(error)));
	CHECK(strstr(error, "no .gpg-id") != NULL);
	pass_gpd_gpg_free(&g);
}

int main(void)
{
	char error_conf[128];

	if (!mkdtemp(root))
		return 1;
	setenv("GIT_CONFIG_GLOBAL", "/dev/null", 1);
	setenv("GIT_CONFIG_NOSYSTEM", "1", 1);
	setenv("HOME", root, 1);
	setenv("GIT_CEILING_DIRECTORIES", root, 1);
	setenv("GIT_AUTHOR_NAME", "Test", 1);
	setenv("GIT_AUTHOR_EMAIL", "test@example.org", 1);
	setenv("GIT_COMMITTER_NAME", "Test", 1);
	setenv("GIT_COMMITTER_EMAIL", "test@example.org", 1);
	unsetenv("GIT_DIR");
	unsetenv("GIT_WORK_TREE");
	unsetenv("GIT_INDEX_FILE");
	unsetenv("PASSWORD_STORE_KEY");
	snprintf(gnupg, sizeof(gnupg), "%s/gnupg", root);
	mkdir(gnupg, 0700);
	setenv("GNUPGHOME", gnupg, 1);
	unsetenv("GPG_AGENT_INFO");
	setenv("GPG_TTY", "/dev/null", 1);
	test_create();
	test_create_without_git();
	test_init_command();
	test_commit();
	snprintf(error_conf, sizeof(error_conf), "%s/gpg-agent.conf", gnupg);
	write_text(error_conf, "pinentry-program /bin/false\n");
	if (make_key("A <a@example.org>") && make_key("B <b@example.org>")) {
		test_changes();
		test_no_recipient();
	} else {
		CHECK(!"cannot generate the test keys");
	}
	const char *kill[] = {"gpgconf", "--homedir", gnupg,
			      "--kill",	 "all",	      NULL};
	run(kill, NULL, 0);
	nftw(root, remove_entry, 16, FTW_DEPTH | FTW_PHYS);
	if (failures) {
		fprintf(stderr, "%d check(s) failed\n", failures);
		return 1;
	}
	puts("all tests passed");
	return 0;
}
