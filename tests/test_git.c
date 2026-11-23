/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Chris <goabonga@pm.me> */

/*
 * Unit tests of the git layer, in temporary repositories that ignore the
 * global and system git configurations, with a temporary GNUPGHOME whose
 * agent never shows a pinentry for the signed commits.
 */

#include "git.h"

#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <git2.h>
#include <gpgme.h>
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

static char root[] = "/tmp/pass-gpd-git-XXXXXX";
static char store[96], plain[96], gnupg[96];

static int remove_entry(const char *path, const struct stat *st, int flag,
			struct FTW *ftw)
{
	(void)st;
	(void)flag;
	(void)ftw;
	return remove(path);
}

/* Runs argv without a shell, its output discarded; true on exit 0. */
static bool run(const char *const *argv)
{
	posix_spawn_file_actions_t actions;
	pid_t pid;
	int status = 0, err;

	posix_spawn_file_actions_init(&actions);
	posix_spawn_file_actions_addopen(&actions, 0, "/dev/null", O_RDONLY, 0);
	posix_spawn_file_actions_addopen(&actions, 1, "/dev/null", O_WRONLY, 0);
	posix_spawn_file_actions_addopen(&actions, 2, "/dev/null", O_WRONLY, 0);
	err = posix_spawnp(&pid, argv[0], &actions, NULL, (char *const *)argv,
			   environ);
	posix_spawn_file_actions_destroy(&actions);
	if (err != 0)
		return false;
	while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
		;
	return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

static void write_file(const char *rel, const char *text)
{
	char path[256];
	FILE *f;

	snprintf(path, sizeof(path), "%s/%s", store, rel);
	f = fopen(path, "w");
	CHECK(f != NULL);
	if (!f)
		return;
	fputs(text, f);
	fclose(f);
}

/* The repository of the store, opened by the test itself. */
static git_repository *repo(void)
{
	git_repository *r = NULL;

	CHECK(git_repository_open(&r, store) == 0);
	return r;
}

/* Sets name to value in the configuration of the repository. */
static void config(const char *name, const char *value)
{
	git_repository *r = repo();
	git_config *cfg = NULL;
	char path[256];

	snprintf(path, sizeof(path), "%s/.git/config", store);
	CHECK(git_config_open_ondisk(&cfg, path) == 0);
	CHECK(git_config_set_string(cfg, name, value) == 0);
	git_config_free(cfg);
	git_repository_free(r);
}

static void unset(const char *name)
{
	git_config *cfg = NULL;
	char path[256];

	snprintf(path, sizeof(path), "%s/.git/config", store);
	CHECK(git_config_open_ondisk(&cfg, path) == 0);
	git_config_delete_entry(cfg, name);
	git_config_free(cfg);
}

/* The value of name in the configuration of the repository. */
static const char *config_value(const char *name)
{
	static char out[512];
	git_config *cfg = NULL;
	git_buf value = GIT_BUF_INIT;
	char path[256];

	*out = '\0';
	snprintf(path, sizeof(path), "%s/.git/config", store);
	if (git_config_open_ondisk(&cfg, path) == 0 &&
	    git_config_get_string_buf(&value, cfg, name) == 0)
		snprintf(out, sizeof(out), "%s", value.ptr);
	git_buf_dispose(&value);
	git_config_free(cfg);
	return out;
}

/* The subjects of the history, newest first, one per line. */
static const char *subjects(void)
{
	static char out[4096];
	git_repository *r = repo();
	git_revwalk *walk = NULL;
	git_oid id;
	size_t len = 0;

	*out = '\0';
	if (r && git_revwalk_new(&walk, r) == 0 &&
	    git_revwalk_push_head(walk) == 0)
		while (git_revwalk_next(&id, walk) == 0) {
			git_commit *c = NULL;
			if (git_commit_lookup(&c, r, &id) == 0)
				len += (size_t)snprintf(
				    out + len, sizeof(out) - len, "%s\n",
				    git_commit_summary(c));
			git_commit_free(c);
		}
	git_revwalk_free(walk);
	git_repository_free(r);
	return out;
}

/* The number of commits of the history. */
static int count(void)
{
	const char *s = subjects();
	int n = 0;

	for (; *s; s++)
		n += *s == '\n';
	return n;
}

static int add_path(const char *root_path, const git_tree_entry *entry,
		    void *payload)
{
	char *out = payload;
	size_t len = strlen(out);

	if (git_tree_entry_type(entry) == GIT_OBJECT_BLOB)
		snprintf(out + len, 4096 - len, "%s%s\n", root_path,
			 git_tree_entry_name(entry));
	return 0;
}

/* The files of the last commit, one per line. */
static const char *files(void)
{
	static char out[4096];
	git_repository *r = repo();
	git_object *tree = NULL;

	*out = '\0';
	if (r && git_revparse_single(&tree, r, "HEAD^{tree}") == 0)
		git_tree_walk((git_tree *)tree, GIT_TREEWALK_PRE, add_path,
			      out);
	git_object_free(tree);
	git_repository_free(r);
	return out;
}

/* The status of the work tree, like `git status --porcelain`, limited to
 * the untracked and changed files. */
static const char *changes(void)
{
	static char out[4096];
	git_repository *r = repo();
	git_status_list *list = NULL;
	git_status_options options;
	size_t len = 0;

	*out = '\0';
	git_status_options_init(&options, GIT_STATUS_OPTIONS_VERSION);
	options.flags = GIT_STATUS_OPT_INCLUDE_UNTRACKED;
	if (r && git_status_list_new(&list, r, &options) == 0)
		for (size_t i = 0; i < git_status_list_entrycount(list); i++) {
			const git_status_entry *e = git_status_byindex(list, i);
			const git_diff_delta *d = e->index_to_workdir
						      ? e->index_to_workdir
						      : e->head_to_index;
			len += (size_t)snprintf(
			    out + len, sizeof(out) - len, "%s %s\n",
			    e->status == GIT_STATUS_WT_NEW ? "??" : "M",
			    d->new_file.path);
		}
	git_status_list_free(list);
	git_repository_free(r);
	return out;
}

/* Whether the last commit has a signature. */
static bool head_signed(void)
{
	git_repository *r = repo();
	git_object *head = NULL;
	git_buf sig = GIT_BUF_INIT, data = GIT_BUF_INIT;
	bool out = false;

	if (r && git_revparse_single(&head, r, "HEAD") == 0 &&
	    git_commit_extract_signature(
		&sig, &data, r, (git_oid *)git_object_id(head), NULL) == 0)
		out = true;
	git_buf_dispose(&sig);
	git_buf_dispose(&data);
	git_object_free(head);
	git_repository_free(r);
	return out;
}

/* Whether the last commit is signed by a good signature of the key of
 * email. */
static bool head_signed_by(const char *email)
{
	git_repository *r = repo();
	git_object *head = NULL;
	git_buf sig = GIT_BUF_INIT, data = GIT_BUF_INIT;
	gpgme_ctx_t ctx = NULL;
	gpgme_data_t s = NULL, d = NULL;
	gpgme_key_t key = NULL;
	bool good = false;

	if (r && git_revparse_single(&head, r, "HEAD") == 0 &&
	    git_commit_extract_signature(
		&sig, &data, r, (git_oid *)git_object_id(head), NULL) == 0 &&
	    gpgme_new(&ctx) == 0 &&
	    gpgme_data_new_from_mem(&s, sig.ptr, sig.size, 0) == 0 &&
	    gpgme_data_new_from_mem(&d, data.ptr, data.size, 0) == 0 &&
	    gpgme_op_verify(ctx, s, d, NULL) == 0) {
		gpgme_verify_result_t result = gpgme_op_verify_result(ctx);
		gpgme_signature_t one = result ? result->signatures : NULL;
		if (one && gpgme_err_code(one->status) == GPG_ERR_NO_ERROR &&
		    gpgme_get_key(ctx, one->fpr, &key, 0) == 0)
			good = strstr(key->uids->email, email) != NULL;
	}
	if (key)
		gpgme_key_unref(key);
	gpgme_data_release(s);
	gpgme_data_release(d);
	if (ctx)
		gpgme_release(ctx);
	git_buf_dispose(&sig);
	git_buf_dispose(&data);
	git_object_free(head);
	git_repository_free(r);
	return good;
}

static bool commit(const char *const *paths, size_t n, const char *message,
		   pass_gpd_gpg *gpg)
{
	char error[512] = "";
	bool ok = pass_gpd_git_commit(store, paths, n, message, gpg, error,
				      sizeof(error));
	if (!ok)
		fprintf(stderr, "  commit: %s\n", error);
	return ok;
}

static void test_messages(void)
{
	static const struct {
		pass_gpd_git_change change;
		const char *message;
	} cases[] = {
	    {PASS_GPD_GIT_ADD_GIVEN, "Add given password for web/a to store."},
	    {PASS_GPD_GIT_ADD_GENERATED, "Add generated password for web/a."},
	    {PASS_GPD_GIT_REPLACE_GENERATED,
	     "Replace generated password for web/a."},
	    {PASS_GPD_GIT_EDIT, "Edit password for web/a using pass-gpd."},
	    {PASS_GPD_GIT_REMOVE, "Remove web/a from store."},
	    {PASS_GPD_GIT_RENAME, "Rename web/a to web/b."},
	    {PASS_GPD_GIT_HOTP, "Increment HOTP counter for web/a."},
	    {PASS_GPD_GIT_OTP_ADD, "Add OTP secret for web/a to store."},
	    {PASS_GPD_GIT_OTP_APPEND, "Append OTP secret for web/a."},
	    {PASS_GPD_GIT_OTP_REPLACE, "Replace OTP secret for web/a."},
	};
	char out[128];

	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		CHECK(pass_gpd_git_message(out, sizeof(out), cases[i].change,
					   "web/a", "web/b"));
		CHECK(strcmp(out, cases[i].message) == 0);
	}
	CHECK(!pass_gpd_git_message(out, sizeof(out), PASS_GPD_GIT_RENAME,
				    "web/a", NULL));
	CHECK(!pass_gpd_git_message(out, sizeof(out), PASS_GPD_GIT_REMOVE, NULL,
				    NULL));
	CHECK(
	    !pass_gpd_git_message(out, 10, PASS_GPD_GIT_REMOVE, "web/a", NULL));
}

static void test_init(void)
{
	git_repository *r = NULL;
	char error[512] = "";

	CHECK(!pass_gpd_git_is_repo(store));
	/* The identity of the test, set locally before the first commit. */
	CHECK(git_repository_init(&r, store, 0) == 0);
	git_repository_free(r);
	config("user.name", "Test");
	config("user.email", "test@example.org");
	CHECK(pass_gpd_git_init(store, NULL, error, sizeof(error)));
	if (*error)
		fprintf(stderr, "  init: %s\n", error);
	CHECK(pass_gpd_git_is_repo(store));
	CHECK(strcmp(subjects(),
		     "Configure git repository for gpg file diff.\n"
		     "Add current contents of password store.\n") == 0);
	CHECK(strcmp(files(), ".gitattributes\n.gpg-id\nweb/github.gpg\n") ==
	      0);
	CHECK(strcmp(config_value("diff.gpg.binary"), "true") == 0);
	CHECK(strncmp(config_value("diff.gpg.textconv"), "gpg -d ", 7) == 0);
	CHECK(*changes() == '\0');
	CHECK(pass_gpd_git_tracked(store, ".gpg-id"));
	CHECK(!pass_gpd_git_tracked(store, "nothing.gpg"));

	char sub[128];
	snprintf(sub, sizeof(sub), "%s/web", store);
	CHECK(!pass_gpd_git_is_repo(sub)); /* not the top of the work tree */
	CHECK(!pass_gpd_git_is_repo(plain));
	CHECK(!pass_gpd_git_tracked(plain, ".gpg-id"));
}

static void test_commits(void)
{
	const char *added[] = {"my entry.gpg"};
	const char *renamed[] = {"my entry.gpg", "new folder/new name.gpg"};
	const char *removed[] = {"new folder/new name.gpg"};
	char from[256], to[256], folder[256];

	write_file("my entry.gpg", "one");
	write_file("unrelated.gpg", "untouched");
	CHECK(commit(added, 1, "Add given password for my entry to store.",
		     NULL));
	CHECK(strncmp(subjects(), "Add given password for my entry to store.\n",
		      42) == 0);
	/* Only the given paths are committed. */
	CHECK(strcmp(changes(), "?? unrelated.gpg\n") == 0);

	write_file("my entry.gpg", "two");
	CHECK(commit(added, 1, "Edit password for my entry using pass-gpd.",
		     NULL));
	CHECK(strncmp(subjects(), "Edit password for my entry using pass-gpd.",
		      42) == 0);
	CHECK(!head_signed()); /* nothing asks for a signature */

	/* No change: nothing is committed. */
	CHECK(count() == 4);
	CHECK(commit(added, 1, "Nothing.", NULL));
	CHECK(count() == 4);

	snprintf(from, sizeof(from), "%s/my entry.gpg", store);
	snprintf(folder, sizeof(folder), "%s/new folder", store);
	snprintf(to, sizeof(to), "%s/new folder/new name.gpg", store);
	CHECK(mkdir(folder, 0700) == 0);
	CHECK(rename(from, to) == 0);
	CHECK(commit(renamed, 2, "Rename my entry to new folder/new name.",
		     NULL));
	CHECK(strncmp(subjects(), "Rename my entry to new folder/new name.\n",
		      40) == 0);
	CHECK(strstr(files(), "new folder/new name.gpg") != NULL);
	CHECK(strstr(files(), "my entry.gpg") == NULL);

	CHECK(unlink(to) == 0);
	CHECK(
	    commit(removed, 1, "Remove new folder/new name from store.", NULL));
	CHECK(strncmp(subjects(), "Remove new folder/new name from store.\n",
		      39) == 0);
	CHECK(strcmp(files(), ".gitattributes\n.gpg-id\nweb/github.gpg\n") ==
	      0);
	CHECK(strcmp(changes(), "?? unrelated.gpg\n") == 0);
}

typedef struct asker {
	const char *answer;
	int calls;
} asker;

static bool ask(void *data, const char *uid_hint, const char *info,
		bool previous_was_bad, char *out, size_t cap)
{
	asker *a = data;

	(void)uid_hint;
	(void)info;
	(void)previous_was_bad;
	a->calls++;
	if (!a->answer)
		return false;
	snprintf(out, cap, "%s", a->answer);
	return true;
}

static void test_signed(void)
{
	const char *added[] = {"signed.gpg"};
	asker answers = {"secret", 0};
	pass_gpd_gpg g;
	char error[512] = "";

	CHECK(pass_gpd_gpg_init(&g, PASS_GPD_GPG_PINENTRY_INTERNAL, ask,
				&answers, error, sizeof(error)));
	/* commit.gpgsign without user.signingkey: the key of the committer's
	 * e-mail, which has no passphrase. */
	config("commit.gpgsign", "true");
	write_file("signed.gpg", "one");
	CHECK(commit(added, 1, "Add given password for signed to store.", &g));
	CHECK(head_signed_by("test@example.org"));
	CHECK(answers.calls == 0);

	/* user.signingkey: a key with a passphrase, asked through the hook
	 * of the internal pinentry. */
	config("user.signingkey", "<b@example.org>");
	write_file("signed.gpg", "two");
	CHECK(commit(added, 1, "Edit password for signed using pass-gpd.", &g));
	CHECK(head_signed_by("b@example.org"));
	CHECK(answers.calls == 1);

	/* Cancelled: nothing is committed. */
	int before = count();
	answers.answer = NULL;
	write_file("signed.gpg", "three");
	CHECK(!pass_gpd_git_commit(store, added, 1, "Edit.", &g, error,
				   sizeof(error)));
	CHECK(strstr(error, "cannot sign with <b@example.org>") != NULL);
	CHECK(count() == before);

	/* Without gpg, a signature asked for is an error, not an unsigned
	 * commit. */
	CHECK(!pass_gpd_git_commit(store, added, 1, "Edit.", NULL, error,
				   sizeof(error)));
	CHECK(strstr(error, "cannot sign") != NULL);

	/* Only the openpgp format is supported. */
	config("gpg.format", "ssh");
	CHECK(!pass_gpd_git_commit(store, added, 1, "Edit.", &g, error,
				   sizeof(error)));
	CHECK(strstr(error, "gpg.format ssh") != NULL);
	CHECK(count() == before);
	config("gpg.format", "openpgp");
	unset("user.signingkey");

	/* pass.signcommits asks for a signature too, like pass -S. */
	config("commit.gpgsign", "false");
	config("pass.signcommits", "true");
	CHECK(commit(added, 1, "Edit password for signed using pass-gpd.", &g));
	CHECK(head_signed_by("test@example.org"));
	config("pass.signcommits", "false");
	write_file("signed.gpg", "four");
	CHECK(commit(added, 1, "Edit password for signed using pass-gpd.", &g));
	CHECK(!head_signed());
	pass_gpd_gpg_free(&g);
}

static void test_errors(void)
{
	const char *missing[] = {"no such entry.gpg"};
	const char *added[] = {"unrelated.gpg"};
	char error[512] = "";

	CHECK(!pass_gpd_git_commit(store, missing, 1, "Add.", NULL, error,
				   sizeof(error)));
	CHECK(strstr(error, "git add:") == error);
	CHECK(strstr(error, "no such entry.gpg") != NULL);
	CHECK(!pass_gpd_git_commit(store, missing, 0, "Add.", NULL, error,
				   sizeof(error)));
	CHECK(!pass_gpd_git_commit(store, added, 1, "", NULL, error,
				   sizeof(error)));
	CHECK(!pass_gpd_git_commit(plain, added, 1, "Add.", NULL, error,
				   sizeof(error)));
	CHECK(strstr(error, "git open:") == error);

	/* Without an identity, the commit says what to set. */
	unset("user.email");
	CHECK(!pass_gpd_git_commit(store, added, 1, "Add.", NULL, error,
				   sizeof(error)));
	CHECK(strstr(error, "user.email") != NULL);
	config("user.email", "test@example.org");
	CHECK(commit(added, 1, "Add given password for unrelated to store.",
		     NULL));
	CHECK(*changes() == '\0');
}

static bool make_key(const char *uid, const char *passphrase)
{
	const char *argv[] = {
	    "gpg",	"--batch",	"--quiet",  "--pinentry-mode",
	    "loopback", "--passphrase", passphrase, "--quick-gen-key",
	    uid,	"default",	"default",  "never",
	    NULL};
	return run(argv);
}

static void start_gnupg(void)
{
	char path[128];
	FILE *f;

	snprintf(path, sizeof(path), "%s/gpg-agent.conf", gnupg);
	f = fopen(path, "w");
	if (f) {
		fputs("allow-loopback-pinentry\npinentry-program /bin/false\n"
		      "default-cache-ttl 0\nmax-cache-ttl 0\n",
		      f);
		fclose(f);
	}
	CHECK(make_key("Test <test@example.org>", ""));
	CHECK(make_key("B <b@example.org>", "secret"));
}

int main(void)
{
	if (!mkdtemp(root))
		return 1;
	snprintf(store, sizeof(store), "%s/store", root);
	snprintf(plain, sizeof(plain), "%s/plain", root);
	snprintf(gnupg, sizeof(gnupg), "%s/gnupg", root);
	/* Never the configurations of the user. */
	setenv("GIT_CONFIG_GLOBAL", "/dev/null", 1);
	setenv("GIT_CONFIG_NOSYSTEM", "1", 1);
	setenv("HOME", root, 1);
	setenv("XDG_CONFIG_HOME", root, 1);
	setenv("GIT_CEILING_DIRECTORIES", root, 1);
	setenv("GNUPGHOME", gnupg, 1);
	setenv("GPG_TTY", "/dev/null", 1);
	unsetenv("GPG_AGENT_INFO");
	unsetenv("DISPLAY");
	unsetenv("WAYLAND_DISPLAY");
	unsetenv("GIT_DIR");
	unsetenv("GIT_WORK_TREE");
	unsetenv("GIT_INDEX_FILE");
	unsetenv("GIT_AUTHOR_NAME");
	unsetenv("GIT_AUTHOR_EMAIL");
	unsetenv("GIT_COMMITTER_NAME");
	unsetenv("GIT_COMMITTER_EMAIL");
	if (mkdir(store, 0700) != 0 || mkdir(plain, 0700) != 0 ||
	    mkdir(gnupg, 0700) != 0)
		return 1;
	git_libgit2_init();
	git_libgit2_opts(GIT_OPT_SET_SEARCH_PATH, GIT_CONFIG_LEVEL_SYSTEM,
			 root);
	git_libgit2_opts(GIT_OPT_SET_SEARCH_PATH, GIT_CONFIG_LEVEL_GLOBAL,
			 root);
	git_libgit2_opts(GIT_OPT_SET_SEARCH_PATH, GIT_CONFIG_LEVEL_XDG, root);
	gpgme_check_version(NULL);
	start_gnupg();
	char web[128];
	snprintf(web, sizeof(web), "%s/web", store);
	if (mkdir(web, 0700) != 0)
		return 1;
	write_file(".gpg-id", "test@example.org\n");
	write_file("web/github.gpg", "x");
	test_messages();
	test_init();
	test_commits();
	test_errors();
	test_signed();
	const char *kill[] = {"gpgconf", "--homedir", gnupg,
			      "--kill",	 "all",	      NULL};
	run(kill);
	git_libgit2_shutdown();
	if (nftw(root, remove_entry, 16, FTW_DEPTH | FTW_PHYS) != 0)
		failures++;
	if (failures) {
		fprintf(stderr, "%d check(s) failed\n", failures);
		return 1;
	}
	puts("all tests passed");
	return 0;
}
