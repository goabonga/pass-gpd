/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Chris <goabonga@pm.me> */

/*
 * Unit tests of the gpg layer, in a temporary GNUPGHOME whose agent never
 * shows a pinentry: its pinentry program is /bin/false, so a test that
 * would ask through gpg-agent fails at once instead of blocking.
 */

#include "gpg.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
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

static char root[] = "/tmp/pass-gpd-gpg-XXXXXX";
static char home[96], store[96];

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

static void write_text(const char *path, const char *text)
{
	FILE *f = fopen(path, "w");

	CHECK(f != NULL);
	if (!f)
		return;
	fputs(text, f);
	fclose(f);
}

/* Writes gpg-agent.conf and restarts the agent so that it reads it. */
static void configure_agent(const char *text)
{
	char path[128];
	const char *kill[] = {"gpgconf", "--homedir", home,
			      "--kill",	 "gpg-agent", NULL};

	snprintf(path, sizeof(path), "%s/gpg-agent.conf", home);
	write_text(path, text);
	run(kill);
}

static const char agent_conf[] = "allow-loopback-pinentry\n"
				 "pinentry-program /bin/false\n"
				 "default-cache-ttl 0\n"
				 "max-cache-ttl 0\n";

static bool make_key(const char *uid, const char *passphrase)
{
	const char *argv[] = {
	    "gpg",	"--batch",	"--quiet",  "--pinentry-mode",
	    "loopback", "--passphrase", passphrase, "--quick-gen-key",
	    uid,	"default",	"default",  "never",
	    NULL};
	return run(argv);
}

typedef struct asker {
	const char *answers[4];
	int calls;
	bool bad[4];
	char hint[256];
} asker;

static bool ask(void *data, const char *uid_hint, const char *info,
		bool previous_was_bad, char *out, size_t cap)
{
	asker *a = data;
	int i = a->calls++;

	(void)info;
	snprintf(a->hint, sizeof(a->hint), "%s", uid_hint);
	if (i >= 4 || !a->answers[i])
		return false;
	a->bad[i] = previous_was_bad;
	snprintf(out, cap, "%s", a->answers[i]);
	return true;
}

static bool encrypt_file(pass_gpd_gpg *g, const char *const *to, size_t n,
			 const char *text, const char *path)
{
	char error[512] = "";
	bool ok = pass_gpd_gpg_encrypt(g, to, n, text, strlen(text), path,
				       error, sizeof(error));
	if (!ok)
		fprintf(stderr, "  encrypt: %s\n", error);
	return ok;
}

static bool decrypts_to(pass_gpd_gpg *g, const char *path, const char *text)
{
	pass_gpd_secret s;
	char error[512] = "";
	bool ok = pass_gpd_gpg_decrypt(g, path, &s, error, sizeof(error));

	if (!ok) {
		fprintf(stderr, "  decrypt: %s\n", error);
		return false;
	}
	ok = s.len == strlen(text) && memcmp(s.data, text, s.len) == 0 &&
	     s.data[s.len] == '\0';
	pass_gpd_secret_free(&s);
	return ok;
}

/* The number of hidden files left in the store folder. */
static int leftovers(void)
{
	DIR *d = opendir(store);
	struct dirent *e;
	int n = 0;

	if (!d)
		return -1;
	while ((e = readdir(d)))
		if (e->d_name[0] == '.' && strcmp(e->d_name, ".") != 0 &&
		    strcmp(e->d_name, "..") != 0)
			n++;
	closedir(d);
	return n;
}

static void test_round_trip(void)
{
	pass_gpd_gpg g;
	char error[512] = "", path[128];
	const char *to[] = {"a@example.org"};
	struct stat st;

	CHECK(pass_gpd_gpg_init(&g, PASS_GPD_GPG_PINENTRY_GPG, NULL, NULL,
				error, sizeof(error)));
	snprintf(path, sizeof(path), "%s/entry.gpg", store);
	CHECK(encrypt_file(&g, to, 1, "hunter2\nlogin: me\n", path));
	CHECK(stat(path, &st) == 0 && (st.st_mode & 0777U) == 0600U);
	CHECK(decrypts_to(&g, path, "hunter2\nlogin: me\n"));
	/* Replacing an entry keeps a single file. */
	CHECK(encrypt_file(&g, to, 1, "new", path));
	CHECK(decrypts_to(&g, path, "new"));
	CHECK(leftovers() == 0);
	/* Binary output, like pass: no ASCII armor. */
	FILE *f = fopen(path, "rb");
	char head[16] = "";
	CHECK(f && fread(head, 1, 5, f) == 5);
	if (f)
		fclose(f);
	CHECK(strncmp(head, "-----", 5) != 0);
	pass_gpd_gpg_free(&g);
}

static void test_two_recipients(void)
{
	pass_gpd_gpg g;
	char error[512] = "", path[128];
	const char *to[] = {"a@example.org", "c@example.org"};
	gpgme_ctx_t ctx;
	gpgme_data_t in, out;
	size_t count = 0;

	CHECK(pass_gpd_gpg_init(&g, PASS_GPD_GPG_PINENTRY_GPG, NULL, NULL,
				error, sizeof(error)));
	snprintf(path, sizeof(path), "%s/shared.gpg", store);
	CHECK(encrypt_file(&g, to, 2, "shared", path));
	CHECK(decrypts_to(&g, path, "shared"));
	pass_gpd_gpg_free(&g);

	CHECK(gpgme_new(&ctx) == 0);
	CHECK(gpgme_data_new_from_file(&in, path, 1) == 0);
	CHECK(gpgme_data_new(&out) == 0);
	CHECK(gpgme_op_decrypt(ctx, in, out) == 0);
	gpgme_decrypt_result_t result = gpgme_op_decrypt_result(ctx);
	for (gpgme_recipient_t r = result ? result->recipients : NULL; r;
	     r = r->next)
		count++;
	CHECK(count == 2);
	gpgme_data_release(in);
	gpgme_data_release(out);
	gpgme_release(ctx);
}

static void test_internal_pinentry(void)
{
	pass_gpd_gpg g;
	asker a = {.answers = {"wrong", "secret"}};
	char error[512] = "", path[128];
	const char *to[] = {"b@example.org"};

	CHECK(pass_gpd_gpg_init(&g, PASS_GPD_GPG_PINENTRY_INTERNAL, ask, &a,
				error, sizeof(error)));
	snprintf(path, sizeof(path), "%s/locked.gpg", store);
	CHECK(encrypt_file(&g, to, 1, "behind a passphrase", path));
	CHECK(a.calls == 0);
	CHECK(decrypts_to(&g, path, "behind a passphrase"));
	CHECK(a.calls == 2);
	CHECK(!a.bad[0] && a.bad[1]);
	CHECK(strstr(a.hint, "b@example.org") != NULL);
	CHECK(!g.fell_back);

	/* A cancel from the hook is a clean error. */
	asker cancel = {.answers = {NULL}};
	pass_gpd_secret s;
	g.ask_data = &cancel;
	CHECK(!pass_gpd_gpg_decrypt(&g, path, &s, error, sizeof(error)));
	CHECK(cancel.calls == 1);
	CHECK(g.cancelled);
	CHECK(strstr(error, "cancel") != NULL);
	CHECK(s.data == NULL && s.len == 0);
	CHECK(!g.fell_back);

	/* Three wrong answers, like the tries of the gpg pinentry. */
	asker wrong = {.answers = {"a", "b", "c", "secret"}};
	g.ask_data = &wrong;
	CHECK(!pass_gpd_gpg_decrypt(&g, path, &s, error, sizeof(error)));
	CHECK(wrong.calls == 3);
	CHECK(!wrong.bad[0] && wrong.bad[1] && wrong.bad[2]);
	CHECK(strstr(error, "Bad passphrase") != NULL);
	CHECK(!g.cancelled && s.data == NULL);
	pass_gpd_gpg_free(&g);

	CHECK(!pass_gpd_gpg_init(&g, PASS_GPD_GPG_PINENTRY_INTERNAL, NULL, NULL,
				 error, sizeof(error)));
}

/* Whether sig is a good detached signature of data by the key of email. */
static bool good_signature(const char *sig, const char *data, const char *email)
{
	gpgme_ctx_t ctx = NULL;
	gpgme_data_t s = NULL, d = NULL;
	gpgme_key_t key = NULL;
	bool good = false;

	if (gpgme_new(&ctx) == 0 &&
	    gpgme_data_new_from_mem(&s, sig, strlen(sig), 0) == 0 &&
	    gpgme_data_new_from_mem(&d, data, strlen(data), 0) == 0 &&
	    gpgme_op_verify(ctx, s, d, NULL) == 0) {
		gpgme_verify_result_t r = gpgme_op_verify_result(ctx);
		gpgme_signature_t one = r ? r->signatures : NULL;
		if (one && gpgme_err_code(one->status) == GPG_ERR_NO_ERROR &&
		    gpgme_get_key(ctx, one->fpr, &key, 0) == 0)
			good = strcmp(key->uids->email, email) == 0;
	}
	if (key)
		gpgme_key_unref(key);
	gpgme_data_release(s);
	gpgme_data_release(d);
	if (ctx)
		gpgme_release(ctx);
	return good;
}

static int suspended, resumed;

static void suspend(void *data, bool on)
{
	(void)data;
	if (on)
		suspended++;
	else
		resumed++;
}

static void test_sign(void)
{
	static const char data[] = "tree 0123\nauthor A\n\ncommit\n";
	pass_gpd_gpg g;
	asker a = {.answers = {"wrong", "secret"}};
	char error[512] = "", *sig = NULL;

	CHECK(pass_gpd_gpg_init(&g, PASS_GPD_GPG_PINENTRY_INTERNAL, ask, &a,
				error, sizeof(error)));
	/* A key without passphrase, by its e-mail: armored and detached. */
	CHECK(pass_gpd_gpg_sign(&g, "<a@example.org>", data, strlen(data), &sig,
				error, sizeof(error)));
	CHECK(sig && strstr(sig, "-----BEGIN PGP SIGNATURE-----") == sig);
	CHECK(sig && good_signature(sig, data, "a@example.org"));
	CHECK(a.calls == 0);
	free(sig);
	sig = NULL;

	/* A passphrase asked through the hook, again when it is wrong. */
	CHECK(pass_gpd_gpg_sign(&g, "<b@example.org>", data, strlen(data), &sig,
				error, sizeof(error)));
	CHECK(sig && good_signature(sig, data, "b@example.org"));
	CHECK(a.calls == 2 && !a.bad[0] && a.bad[1]);
	free(sig);
	sig = NULL;

	/* A cancel, an unknown key: clean errors. */
	asker cancel = {.answers = {NULL}};
	g.ask_data = &cancel;
	CHECK(!pass_gpd_gpg_sign(&g, "<b@example.org>", data, strlen(data),
				 &sig, error, sizeof(error)));
	CHECK(g.cancelled && sig == NULL);
	CHECK(strstr(error, "cancel") != NULL);
	CHECK(!pass_gpd_gpg_sign(&g, "<nobody@example.org>", data, strlen(data),
				 &sig, error, sizeof(error)));
	CHECK(strstr(error, "nobody@example.org") != NULL && sig == NULL);
	pass_gpd_gpg_free(&g);

	/* In the gpg mode, the hook gets the terminal around the
	 * signature. */
	CHECK(pass_gpd_gpg_init(&g, PASS_GPD_GPG_PINENTRY_GPG, NULL, NULL,
				error, sizeof(error)));
	g.suspend = suspend;
	CHECK(pass_gpd_gpg_sign(&g, "<a@example.org>", data, strlen(data), &sig,
				error, sizeof(error)));
	CHECK(sig && good_signature(sig, data, "a@example.org"));
	CHECK(suspended == 1 && resumed == 1);
	free(sig);
	pass_gpd_gpg_free(&g);
}

static void test_errors(void)
{
	pass_gpd_gpg g;
	pass_gpd_secret s;
	char error[512] = "", path[128], missing[128];
	const char *unknown[] = {"a@example.org", "nobody@example.org"};

	CHECK(pass_gpd_gpg_init(&g, PASS_GPD_GPG_PINENTRY_GPG, NULL, NULL,
				error, sizeof(error)));
	snprintf(path, sizeof(path), "%s/never.gpg", store);
	CHECK(!pass_gpd_gpg_encrypt(&g, unknown, 2, "x", 1, path, error,
				    sizeof(error)));
	CHECK(strstr(error, "nobody@example.org") != NULL);
	CHECK(access(path, F_OK) != 0);
	CHECK(!pass_gpd_gpg_encrypt(&g, unknown, 0, "x", 1, path, error,
				    sizeof(error)));
	CHECK(leftovers() == 0);

	/* A failed encryption leaves no temporary file behind. */
	snprintf(missing, sizeof(missing), "%s/no/such/folder.gpg", store);
	CHECK(!pass_gpd_gpg_encrypt(&g, unknown, 1, "x", 1, missing, error,
				    sizeof(error)));
	snprintf(path, sizeof(path), "%s/folder.gpg", store);
	CHECK(mkdir(path, 0700) == 0); /* the rename fails on a folder */
	CHECK(!pass_gpd_gpg_encrypt(&g, unknown, 1, "x", 1, path, error,
				    sizeof(error)));
	CHECK(leftovers() == 0);
	rmdir(path);

	CHECK(!pass_gpd_gpg_decrypt(&g, missing, &s, error, sizeof(error)));
	CHECK(strstr(error, missing) != NULL);
	snprintf(path, sizeof(path), "%s/plain.gpg", store);
	write_text(path, "not encrypted");
	CHECK(!pass_gpd_gpg_decrypt(&g, path, &s, error, sizeof(error)));
	CHECK(s.data == NULL);
	unlink(path);
	pass_gpd_gpg_free(&g);
}

static void test_fallback(void)
{
	pass_gpd_gpg g;
	asker a = {.answers = {"secret"}};
	pass_gpd_secret s;
	char error[512] = "", path[128];

	/* The agent refuses the loopback pinentry and its own pinentry
	 * fails at once: the decryption fails, but in the gpg mode. */
	configure_agent("no-allow-loopback-pinentry\n"
			"pinentry-program /bin/false\n");
	CHECK(pass_gpd_gpg_init(&g, PASS_GPD_GPG_PINENTRY_INTERNAL, ask, &a,
				error, sizeof(error)));
	snprintf(path, sizeof(path), "%s/locked.gpg", store);
	CHECK(!pass_gpd_gpg_decrypt(&g, path, &s, error, sizeof(error)));
	CHECK(strstr(error, "locked.gpg") != NULL);
	CHECK(g.fell_back);
	CHECK(g.mode == PASS_GPD_GPG_PINENTRY_GPG);
	CHECK(a.calls == 0);
	/* A key without passphrase still decrypts in the gpg mode. */
	snprintf(path, sizeof(path), "%s/entry.gpg", store);
	CHECK(decrypts_to(&g, path, "new"));
	pass_gpd_gpg_free(&g);
	configure_agent(agent_conf);
}

static void test_loopback_probe(void)
{
	pass_gpd_gpg g;
	asker a = {.answers = {"secret"}};
	char error[512] = "";

	/* The agent allows the loopback pinentry: nothing changes. */
	CHECK(pass_gpd_gpg_init(&g, PASS_GPD_GPG_PINENTRY_INTERNAL, ask, &a,
				error, sizeof(error)));
	CHECK(!pass_gpd_gpg_check_loopback(&g));
	CHECK(g.mode == PASS_GPD_GPG_PINENTRY_INTERNAL && !g.fell_back);
	pass_gpd_gpg_free(&g);

	/* It refuses it: known before anything is decrypted, so that a
	 * working pinentry of the agent is not used behind the back of the
	 * interface. */
	configure_agent("no-allow-loopback-pinentry\n"
			"pinentry-program /bin/false\n");
	CHECK(pass_gpd_gpg_init(&g, PASS_GPD_GPG_PINENTRY_INTERNAL, ask, &a,
				error, sizeof(error)));
	CHECK(pass_gpd_gpg_check_loopback(&g));
	CHECK(g.fell_back && g.mode == PASS_GPD_GPG_PINENTRY_GPG);
	CHECK(pass_gpd_gpg_check_loopback(&g)); /* asked once, remembered */
	CHECK(a.calls == 0);
	pass_gpd_gpg_free(&g);

	/* The gpg mode never asks. */
	CHECK(pass_gpd_gpg_init(&g, PASS_GPD_GPG_PINENTRY_GPG, NULL, NULL,
				error, sizeof(error)));
	CHECK(!pass_gpd_gpg_check_loopback(&g));
	CHECK(!g.fell_back);
	pass_gpd_gpg_free(&g);
	configure_agent(agent_conf);
}

static void test_secret(void)
{
	pass_gpd_secret s = {0};

	pass_gpd_secret_free(&s); /* safe on a zeroed secret */
	CHECK(pass_gpd_gpg_harden());
	/* A decryption large enough to grow the buffer several times. */
	pass_gpd_gpg g;
	char error[512] = "", path[128], big[5000];
	const char *to[] = {"a@example.org"};
	memset(big, 'x', sizeof(big) - 1);
	big[sizeof(big) - 1] = '\0';
	CHECK(pass_gpd_gpg_init(&g, PASS_GPD_GPG_PINENTRY_GPG, NULL, NULL,
				error, sizeof(error)));
	snprintf(path, sizeof(path), "%s/big.gpg", store);
	CHECK(encrypt_file(&g, to, 1, big, path));
	CHECK(pass_gpd_gpg_decrypt(&g, path, &s, error, sizeof(error)));
	CHECK(s.len == sizeof(big) - 1 && s.cap > s.len);
	CHECK(s.data && memcmp(s.data, big, s.len) == 0);
	CHECK(s.locked); /* mlock() is allowed within RLIMIT_MEMLOCK */
	pass_gpd_gpg_free(&g);
	pass_gpd_secret_free(&s);
	CHECK(s.data == NULL && s.len == 0 && s.cap == 0 && !s.locked);
}

static int cleanup(void)
{
	const char *kill[] = {"gpgconf", "--homedir", home,
			      "--kill",	 "gpg-agent", NULL};
	const char *rm[] = {"rm", "-rf", root, NULL};

	run(kill);
	return run(rm) ? 0 : 1;
}

int main(void)
{
	if (!mkdtemp(root))
		return 1;
	snprintf(home, sizeof(home), "%s/gnupg", root);
	snprintf(store, sizeof(store), "%s/store", root);
	if (mkdir(home, 0700) != 0 || mkdir(store, 0700) != 0)
		return 1;
	setenv("GNUPGHOME", home, 1);
	unsetenv("GPG_AGENT_INFO");
	unsetenv("DISPLAY");
	unsetenv("WAYLAND_DISPLAY");
	setenv("GPG_TTY", "/dev/null", 1);
	configure_agent(agent_conf);
	if (!make_key("A <a@example.org>", "") ||
	    !make_key("B <b@example.org>", "secret") ||
	    !make_key("C <c@example.org>", "")) {
		fprintf(stderr, "cannot generate the test keys\n");
		cleanup();
		return 1;
	}
	test_round_trip();
	test_two_recipients();
	test_internal_pinentry();
	test_sign();
	test_errors();
	test_fallback();
	test_loopback_probe();
	test_secret();
	failures += cleanup();
	if (failures) {
		fprintf(stderr, "%d check(s) failed\n", failures);
		return 1;
	}
	puts("all tests passed");
	return 0;
}
