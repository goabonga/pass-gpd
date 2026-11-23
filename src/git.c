/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Chris <goabonga@pm.me> */

#include "git.h"

#include <errno.h>
#include <git2.h>
#include <git2/sys/repository.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

enum { PATH_MAX_ = 4096 };

static const char init_message[] = "Add current contents of password store.";
static const char attributes_message[] =
    "Configure git repository for gpg file diff.";
static const char textconv[] =
    "gpg -d --quiet --yes --compress-algo=none --no-encrypt-to --batch "
    "--use-agent";

bool pass_gpd_git_message(char *out, size_t cap, pass_gpd_git_change change,
			  const char *name, const char *to)
{
	int n;

	if (!out || !cap || !name)
		return false;
	switch (change) {
	case PASS_GPD_GIT_ADD_GIVEN:
		n = snprintf(out, cap, "Add given password for %s to store.",
			     name);
		break;
	case PASS_GPD_GIT_ADD_GENERATED:
		n = snprintf(out, cap, "Add generated password for %s.", name);
		break;
	case PASS_GPD_GIT_REPLACE_GENERATED:
		n = snprintf(out, cap, "Replace generated password for %s.",
			     name);
		break;
	case PASS_GPD_GIT_EDIT:
		n = snprintf(out, cap, "Edit password for %s using pass-gpd.",
			     name);
		break;
	case PASS_GPD_GIT_REMOVE:
		n = snprintf(out, cap, "Remove %s from store.", name);
		break;
	case PASS_GPD_GIT_RENAME:
		if (!to)
			return false;
		n = snprintf(out, cap, "Rename %s to %s.", name, to);
		break;
	case PASS_GPD_GIT_HOTP:
		n = snprintf(out, cap, "Increment HOTP counter for %s.", name);
		break;
	case PASS_GPD_GIT_OTP_ADD:
		n = snprintf(out, cap, "Add OTP secret for %s to store.", name);
		break;
	case PASS_GPD_GIT_OTP_APPEND:
		n = snprintf(out, cap, "Append OTP secret for %s.", name);
		break;
	case PASS_GPD_GIT_OTP_REPLACE:
		n = snprintf(out, cap, "Replace OTP secret for %s.", name);
		break;
	default:
		return false;
	}
	return n >= 0 && (size_t)n < cap;
}

/* Writes the error message, when there is a buffer for it. */
__attribute__((format(printf, 3, 4))) static void
report(char *error, size_t cap, const char *format, ...)
{
	va_list args;

	if (!error || !cap)
		return;
	va_start(args, format);
	vsnprintf(error, cap, format, args);
	va_end(args);
}

/* Reports the last error of libgit2 for what. */
static bool failure(const char *what, char *error, size_t cap)
{
	const git_error *e = git_error_last();

	report(error, cap, "git %s: %s", what,
	       e && e->message ? e->message : "failed");
	return false;
}

static bool flag(const char *name)
{
	const char *value = getenv(name);

	return value && (!strcmp(value, "1") || !strcasecmp(value, "true") ||
			 !strcasecmp(value, "yes"));
}

/* Adds the file path to cfg at level when it is a regular file. */
static int add_file(git_config *cfg, const char *path, git_config_level_t level,
		    const git_repository *repo)
{
	struct stat st;

	if (!path || !*path || stat(path, &st) != 0 || !S_ISREG(st.st_mode))
		return 0;
	return git_config_add_file_ondisk(cfg, path, level, repo, 0);
}

/* Adds the configuration file found by find to cfg at level. */
static int add_found(git_config *cfg, int (*find)(git_buf *),
		     git_config_level_t level, const git_repository *repo)
{
	git_buf path = GIT_BUF_INIT;
	int rc = find(&path) == 0 ? add_file(cfg, path.ptr, level, repo) : 0;

	git_buf_dispose(&path);
	return rc;
}

/*
 * The configuration git reads: the system file (unless
 * GIT_CONFIG_NOSYSTEM), the global ones (or GIT_CONFIG_GLOBAL), then the
 * file of the repository.
 */
static int use_git_config(git_repository *repo)
{
	const char *global = getenv("GIT_CONFIG_GLOBAL");
	char local[PATH_MAX_];
	git_config *cfg;
	int rc = git_config_new(&cfg);

	if (rc)
		return rc;
	if (!flag("GIT_CONFIG_NOSYSTEM"))
		rc = add_found(cfg, git_config_find_system,
			       GIT_CONFIG_LEVEL_SYSTEM, repo);
	if (!rc && global)
		rc = add_file(cfg, global, GIT_CONFIG_LEVEL_GLOBAL, repo);
	if (!rc && !global)
		rc = add_found(cfg, git_config_find_xdg, GIT_CONFIG_LEVEL_XDG,
			       repo);
	if (!rc && !global)
		rc = add_found(cfg, git_config_find_global,
			       GIT_CONFIG_LEVEL_GLOBAL, repo);
	if (!rc && (size_t)snprintf(local, sizeof(local), "%sconfig",
				    git_repository_path(repo)) < sizeof(local))
		rc = add_file(cfg, local, GIT_CONFIG_LEVEL_LOCAL, repo);
	if (!rc)
		rc = git_repository_set_config(repo, cfg);
	git_config_free(cfg);
	return rc;
}

/* Opens the repository whose work tree is store, with git's configuration. */
static bool open_repo(const char *store, git_repository **repo, char *error,
		      size_t cap)
{
	*repo = NULL;
	if (git_repository_open_ext(repo, store, GIT_REPOSITORY_OPEN_NO_SEARCH,
				    NULL) != 0)
		return failure("open", error, cap);
	if (git_repository_is_bare(*repo) || use_git_config(*repo) != 0) {
		if (git_repository_is_bare(*repo))
			report(error, cap, "git open: %s is bare", store);
		else
			failure("config", error, cap);
		git_repository_free(*repo);
		*repo = NULL;
		return false;
	}
	return true;
}

bool pass_gpd_git_is_repo(const char *store)
{
	git_repository *repo = NULL;
	char *a, *b = NULL;
	bool same = false;

	git_libgit2_init();
	if (git_repository_open_ext(&repo, store, GIT_REPOSITORY_OPEN_NO_SEARCH,
				    NULL) == 0 &&
	    git_repository_workdir(repo)) {
		a = realpath(git_repository_workdir(repo), NULL);
		b = realpath(store, NULL);
		same = a && b && strcmp(a, b) == 0;
		free(a);
	}
	free(b);
	git_repository_free(repo);
	git_libgit2_shutdown();
	return same;
}

bool pass_gpd_git_tracked(const char *store, const char *path)
{
	git_repository *repo = NULL;
	git_index *index = NULL;
	bool tracked = false;

	git_libgit2_init();
	if (open_repo(store, &repo, NULL, 0) &&
	    git_repository_index(&index, repo) == 0)
		tracked = git_index_get_bypath(index, path, 0) != NULL;
	git_index_free(index);
	git_repository_free(repo);
	git_libgit2_shutdown();
	return tracked;
}

/* The boolean name of the configuration, false when it is unset. */
static bool config_bool(git_config *cfg, const char *name)
{
	int value = 0;

	return git_config_get_bool(&value, cfg, name) == 0 && value;
}

/*
 * The key signing the commits of repo, in key (empty: no signature):
 * user.signingkey, else the e-mail of the committer, like git. False on a
 * format of signature other than openpgp.
 */
static bool signing_key(git_repository *repo, const git_signature *committer,
			char *key, size_t size, char *error, size_t cap)
{
	git_config *cfg = NULL;
	git_buf value = GIT_BUF_INIT;
	bool ok = true;

	*key = '\0';
	if (git_repository_config_snapshot(&cfg, repo) != 0)
		return failure("config", error, cap);
	if (config_bool(cfg, "commit.gpgsign") ||
	    config_bool(cfg, "pass.signcommits")) {
		if (git_config_get_string_buf(&value, cfg, "gpg.format") == 0 &&
		    strcmp(value.ptr, "openpgp") != 0) {
			report(error, cap,
			       "git commit: cannot sign with gpg.format %s: "
			       "only openpgp is supported",
			       value.ptr);
			ok = false;
		} else {
			git_buf_dispose(&value);
			if (git_config_get_string_buf(&value, cfg,
						      "user.signingkey") == 0 &&
			    *value.ptr)
				snprintf(key, size, "%s", value.ptr);
			else
				snprintf(key, size, "<%s>", committer->email);
		}
	}
	git_buf_dispose(&value);
	git_config_free(cfg);
	return ok;
}

/* Points HEAD (or the branch it names) to the commit id. */
static int update_head(git_repository *repo, const git_oid *id,
		       const char *message, bool initial)
{
	git_reference *head = NULL, *moved = NULL;
	char log[1024];
	int rc;

	snprintf(log, sizeof(log), "commit%s: %.*s",
		 initial ? " (initial)" : "", (int)strcspn(message, "\n"),
		 message);
	rc = git_reference_lookup(&head, repo, "HEAD");
	if (rc)
		return rc;
	if (git_reference_type(head) == GIT_REFERENCE_SYMBOLIC)
		rc = git_reference_create(&moved, repo,
					  git_reference_symbolic_target(head),
					  id, 1, log);
	else
		rc = git_reference_set_target(&moved, head, id, log);
	git_reference_free(moved);
	git_reference_free(head);
	return rc;
}

/* Writes the commit of tree with message on top of parent (may be NULL),
 * signed when the configuration asks for it. */
static bool write_commit(git_repository *repo, const git_tree *tree,
			 const git_commit *parent, const char *message,
			 pass_gpd_gpg *gpg, char *error, size_t cap)
{
	git_signature *author = NULL, *committer = NULL;
	git_buf content = GIT_BUF_INIT;
	char key[512], *signature = NULL, *text = NULL;
	const git_commit *parents[] = {parent};
	git_oid id;
	bool ok = false;

	if (git_signature_default_from_env(&author, &committer, repo) != 0) {
		report(error, cap,
		       "git commit: no identity: set user.name and "
		       "user.email in the git configuration");
		return false;
	}
	size_t len = strlen(message);
	text = malloc(len + 2);
	if (!text) {
		report(error, cap, "git commit: %s", strerror(ENOMEM));
		goto done;
	}
	memcpy(text, message, len);
	memcpy(text + len, "\n", 2);
	if (!signing_key(repo, committer, key, sizeof(key), error, cap))
		goto done;
	if (git_commit_create_buffer(&content, repo, author, committer, NULL,
				     text, tree, parent ? 1 : 0,
				     parents) != 0) {
		failure("commit", error, cap);
		goto done;
	}
	if (*key && !gpg) {
		report(error, cap,
		       "git commit: cannot sign: gpg is not "
		       "available");
		goto done;
	}
	if (*key && !pass_gpd_gpg_sign(gpg, key, content.ptr, content.size,
				       &signature, error, cap))
		goto done;
	if (git_commit_create_with_signature(&id, repo, content.ptr, signature,
					     NULL) != 0 ||
	    update_head(repo, &id, text, !parent) != 0) {
		failure("commit", error, cap);
		goto done;
	}
	ok = true;
done:
	free(signature);
	free(text);
	git_buf_dispose(&content);
	git_signature_free(author);
	git_signature_free(committer);
	return ok;
}

/* Whether the file path of the work tree exists. */
static bool on_disk(git_repository *repo, const char *path)
{
	char full[PATH_MAX_];
	struct stat st;

	return (size_t)snprintf(full, sizeof(full), "%s%s",
				git_repository_workdir(repo),
				path) < sizeof(full) &&
	       lstat(full, &st) == 0;
}

/* Whether path is in tree. */
static bool in_tree(const git_tree *tree, const char *path)
{
	git_tree_entry *entry = NULL;
	bool found = tree && git_tree_entry_bypath(&entry, tree, path) == 0;

	git_tree_entry_free(entry);
	return found;
}

/*
 * Stages the paths in index and gives in *id the tree of base with only
 * them changed; "." stages the whole work tree and takes the index.
 */
static bool stage(git_repository *repo, git_index *index, git_tree *base,
		  const char *const *paths, size_t n, git_oid *id, char *error,
		  size_t cap)
{
	git_tree_update *updates;
	bool ok = true;

	if (n == 1 && strcmp(paths[0], ".") == 0) {
		if (git_index_add_all(index, NULL, GIT_INDEX_ADD_DEFAULT, NULL,
				      NULL) != 0 ||
		    git_index_update_all(index, NULL, NULL, NULL) != 0 ||
		    git_index_write(index) != 0 ||
		    git_index_write_tree(id, index) != 0)
			return failure("add", error, cap);
		return true;
	}
	updates = calloc(n, sizeof(*updates));
	if (!updates) {
		report(error, cap, "git add: %s", strerror(ENOMEM));
		return false;
	}
	for (size_t i = 0; ok && i < n; i++) {
		updates[i].path = paths[i];
		if (on_disk(repo, paths[i])) {
			const git_index_entry *entry;
			ok = git_index_add_bypath(index, paths[i]) == 0 &&
			     (entry = git_index_get_bypath(index, paths[i],
							   0)) != NULL;
			if (ok) {
				updates[i].action = GIT_TREE_UPDATE_UPSERT;
				updates[i].id = entry->id;
				updates[i].filemode =
				    (git_filemode_t)entry->mode;
			} else {
				failure("add", error, cap);
			}
		} else if (git_index_get_bypath(index, paths[i], 0) ||
			   in_tree(base, paths[i])) {
			updates[i].action = GIT_TREE_UPDATE_REMOVE;
			git_index_remove_bypath(index, paths[i]);
			if (!in_tree(base, paths[i]))
				updates[i].path = NULL; /* never committed */
		} else {
			report(error, cap,
			       "git add: %s: not in the work tree nor in git",
			       paths[i]);
			ok = false;
		}
	}
	/* Removals of paths never committed have nothing to update. */
	size_t kept = 0;
	for (size_t i = 0; ok && i < n; i++)
		if (updates[i].path)
			updates[kept++] = updates[i];
	if (ok && (git_index_write(index) != 0 ||
		   git_tree_create_updated(id, repo, base, kept, updates) != 0))
		ok = failure("add", error, cap);
	free(updates);
	return ok;
}

bool pass_gpd_git_commit(const char *store, const char *const *paths, size_t n,
			 const char *message, pass_gpd_gpg *gpg, char *error,
			 size_t cap)
{
	git_repository *repo = NULL;
	git_index *index = NULL;
	git_commit *parent = NULL;
	git_tree *base = NULL, *tree = NULL;
	git_oid id;
	bool ok = false;

	if (n == 0 || !message || !*message) {
		report(error, cap, "git commit: %s",
		       n == 0 ? "no path" : "empty message");
		return false;
	}
	git_libgit2_init();
	if (!open_repo(store, &repo, error, cap))
		goto done;
	git_object *top = NULL;
	int head = git_revparse_single(&top, repo, "HEAD^{commit}");
	if (head != 0 && head != GIT_ENOTFOUND && head != GIT_EUNBORNBRANCH) {
		failure("commit", error, cap);
		goto done;
	}
	parent = (git_commit *)top;
	if (parent && git_commit_tree(&base, parent) != 0) {
		failure("commit", error, cap);
		goto done;
	}
	if (git_repository_index(&index, repo) != 0) {
		failure("add", error, cap);
		goto done;
	}
	if (!stage(repo, index, base, paths, n, &id, error, cap))
		goto done;
	if (base && git_oid_equal(&id, git_tree_id(base))) {
		ok = true; /* nothing changed, like pass */
		goto done;
	}
	if (git_tree_lookup(&tree, repo, &id) != 0) {
		failure("commit", error, cap);
		goto done;
	}
	ok = write_commit(repo, tree, parent, message, gpg, error, cap);
done:
	git_tree_free(tree);
	git_tree_free(base);
	git_commit_free(parent);
	git_index_free(index);
	git_repository_free(repo);
	git_libgit2_shutdown();
	return ok;
}

static bool write_attributes(const char *store, char *error, size_t cap)
{
	char path[PATH_MAX_];
	int n = snprintf(path, sizeof(path), "%s/.gitattributes", store);
	FILE *f;
	bool ok;

	if (n < 0 || (size_t)n >= sizeof(path)) {
		report(error, cap, "cannot write %s/.gitattributes", store);
		return false;
	}
	f = fopen(path, "w");
	ok = f && fputs("*.gpg diff=gpg\n", f) != EOF;
	if (f && fclose(f) != 0)
		ok = false;
	if (!ok)
		report(error, cap, "cannot write %s: %s", path,
		       strerror(errno));
	return ok;
}

/* The gpg diff driver of pass, in the configuration of the repository. */
static bool configure_diff(const char *store, char *error, size_t cap)
{
	git_repository *repo = NULL;
	git_config *cfg = NULL;
	char path[PATH_MAX_];
	bool ok = false;

	if (git_repository_open_ext(&repo, store, GIT_REPOSITORY_OPEN_NO_SEARCH,
				    NULL) != 0 ||
	    (size_t)snprintf(path, sizeof(path), "%sconfig",
			     git_repository_path(repo)) >= sizeof(path) ||
	    git_config_open_ondisk(&cfg, path) != 0 ||
	    git_config_set_bool(cfg, "diff.gpg.binary", 1) != 0 ||
	    git_config_set_string(cfg, "diff.gpg.textconv", textconv) != 0)
		failure("config", error, cap);
	else
		ok = true;
	git_config_free(cfg);
	git_repository_free(repo);
	return ok;
}

bool pass_gpd_git_init(const char *store, pass_gpd_gpg *gpg, char *error,
		       size_t cap)
{
	const char *all[] = {"."};
	const char *attributes[] = {".gitattributes"};
	git_repository *repo = NULL;
	bool ok;

	git_libgit2_init();
	ok = git_repository_init(&repo, store, 0) == 0;
	if (!ok)
		failure("init", error, cap);
	git_repository_free(repo);
	ok =
	    ok &&
	    pass_gpd_git_commit(store, all, 1, init_message, gpg, error, cap) &&
	    write_attributes(store, error, cap) &&
	    pass_gpd_git_commit(store, attributes, 1, attributes_message, gpg,
				error, cap) &&
	    configure_diff(store, error, cap);
	git_libgit2_shutdown();
	return ok;
}
