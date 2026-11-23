/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Chris <goabonga@pm.me> */

#include "browse.h"
#include "clipboard.h"
#include "config.h"
#include "editdlg.h"
#include "entry.h"
#include "generate.h"
#include "gpg.h"
#include "help.h"
#include "otp.h"
#include "otpdlg.h"
#include "pass-gpd.h"
#include "pinentry.h"
#include "sharedlg.h"
#include "store.h"
#include "vault.h"

#include <ctui/dialog.h>
#include <ctui/image.h>
#include <ctui/statusbar.h>
#include <ctui/tabbar.h>
#include <ctui/text.h>
#include <ctui/theme.h>
#include <curses.h>
#include <locale.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#define BRAND_UNICODE "\xef\x80\xa3" /* a padlock (Nerd Fonts) */
#define BRAND_ASCII "[#]"

enum { KEY_ESC = 27 };

/* The dialog over the screen. */
typedef enum dialog {
	DIALOG_NONE,
	DIALOG_GIT_INIT,  /* confirm: make the store a git repository */
	DIALOG_DELETE,	  /* confirm: delete the target */
	DIALOG_OVERWRITE, /* confirm: replace the entry at the new name */
	DIALOG_ADD_NAME,  /* prompt: the name of a new entry */
	DIALOG_RENAME,	  /* prompt: the new name of the target */
	DIALOG_PASSWORD,  /* secret: the password of a new entry */
	DIALOG_RETYPE,	  /* secret: the same again */
	DIALOG_EDIT,	  /* editor: the whole text of the target */
	DIALOG_SHARE,	  /* share: a secret of the target, with a phone */
	DIALOG_OTP_NAME,  /* prompt: the entry of an OTP secret */
	DIALOG_OTP_URI,	  /* otp: the otpauth:// URI of the secret */
} dialog;

/* What a confirmed overwrite continues. */
typedef enum pending {
	PENDING_ADD,
	PENDING_RENAME,
} pending;

#define PASSWORD_MAX 1025
#define OTP_URI_MAX 2048  /* the longest otpauth:// line read, with its NUL */
#define SHARE_POLL_MS 100 /* how often a running share is served */

typedef struct app {
	const pass_gpd_config *config;
	pass_gpd_pinentry *pinentry; /* the open passphrase dialog */
	double clear_terminal_at;    /* when to clear the terminal clipboard */
	pass_gpd_store_list entries;
	pass_gpd_gpg gpg;
	ctui_confirm confirm;
	pass_gpd_vault vault;
	ctui_prompt prompt;
	pass_gpd_help help;
	pass_gpd_pinentry secret;
	pass_gpd_browse browse;
	pass_gpd_editdlg editor;
	pass_gpd_otpdlg otp;
	pass_gpd_entry entry;
	pass_gpd_sharedlg share;
	pass_gpd_entry share_entry; /* the entry being shared */
	dialog dialog;
	pending pending;
	ctui_tone message_tone;
	bool has_store, has_gpg, told_fallback;
	char message[256];
	char store_error[512];
	char password[PASSWORD_MAX], retype[PASSWORD_MAX];
	char share_text[PASSWORD_MAX];		     /* what the phone gets */
	char otp_uri[OTP_URI_MAX];		     /* the URI typed */
	char hotp_code[PASS_GPD_OTP_DIGITS_MAX + 1]; /* the last one made */
	pass_gpd_store store;
	char target[PASS_GPD_STORE_PATH_MAX];	 /* the entry acted on */
	char name[PASS_GPD_STORE_PATH_MAX];	 /* the text of the prompt */
	char hotp_name[PASS_GPD_STORE_PATH_MAX]; /* the entry of hotp_code */
} app;

static void say(app *a, ctui_tone tone, const char *text)
{
	size_t n = strnlen(text, sizeof(a->message) - 1);

	memcpy(a->message, text, n);
	a->message[n] = '\0';
	a->message_tone = tone;
}

/* The brand on green and its divider into the bar. */
static void draw_brand(const char *lock)
{
	const ctui_palette *palette = ctui_theme_palette();
	char text[32];

	snprintf(text, sizeof(text), " %s ", lock);
	int x = ctui_put(0, 0, COLS, text,
			 ctui_attr_color(palette->dark, palette->green));
	ctui_put(0, x, COLS - x, ctui_theme_glyphs()->hard_right,
		 ctui_attr_color(palette->green,
				 ctui_tone_background(CTUI_TONE_BAR)));
}

/* The rows between the bars. */
static int body_rows(void)
{
	return LINES > 2 ? LINES - 2 : 0;
}

static void draw_missing_store(const app *a)
{
	int muted = ctui_attr(CTUI_PAIR_MUTED, false);
	char line[PASS_GPD_STORE_PATH_MAX + 64];

	snprintf(line, sizeof(line), "No password store at %s.",
		 a->store.dir[0] ? a->store.dir : "~/.password-store");
	ctui_put(2, 2, COLS - 2, line, ctui_attr(CTUI_PAIR_ERROR, false));
	ctui_put(4, 2, COLS - 2,
		 "Create one with pass-gpd --init GPG-ID, or pass init GPG-ID.",
		 muted);
}

/* The OTP of the otpauth:// line of an entry; false when there is none
 * or it is invalid. */
static bool entry_otp(const pass_gpd_entry *e, pass_gpd_otp *otp)
{
	char line[2048], error[128];
	size_t len;
	const char *uri;

	if (!e->open || !e->text.data)
		return false;
	uri = pass_gpd_otp_find(e->text.data, &len);
	if (!uri || len >= sizeof(line))
		return false;
	memcpy(line, uri, len);
	line[len] = '\0';
	bool ok = pass_gpd_otp_parse(otp, line, error, sizeof(error));
	explicit_bzero(line, sizeof(line));
	return ok;
}

/* The OTP row of the open entry: the current TOTP code and its seconds
 * left, or the last HOTP code made. */
static void draw_otp(const app *a, int y)
{
	pass_gpd_otp otp;
	char code[PASS_GPD_OTP_DIGITS_MAX + 1] = "", text[96];
	time_t now = time(NULL);

	if (!entry_otp(&a->entry, &otp)) {
		if (pass_gpd_entry_is_otp(&a->entry)) {
			ctui_put(y, 1, 10, "OTP",
				 ctui_attr(CTUI_PAIR_MUTED, false));
			ctui_put(y, 11, COLS - 11, "invalid otpauth:// URI",
				 ctui_attr(CTUI_PAIR_ERROR, false));
		}
		return;
	}
	if (otp.type == PASS_GPD_OTP_TOTP &&
	    pass_gpd_otp_code(&otp, now, code, sizeof(code)))
		snprintf(text, sizeof(text), "%s  %us left", code,
			 pass_gpd_otp_remaining(&otp, now));
	else if (otp.type == PASS_GPD_OTP_HOTP &&
		 !strcmp(a->hotp_name, a->entry.name) && a->hotp_code[0])
		snprintf(text, sizeof(text), "%s  (counter %llu)", a->hotp_code,
			 (unsigned long long)otp.counter);
	else
		snprintf(text, sizeof(text), "counter %llu, not generated",
			 (unsigned long long)otp.counter);
	pass_gpd_otp_wipe(&otp);
	ctui_put(y, 1, 10, "OTP", ctui_attr(CTUI_PAIR_MUTED, false));
	ctui_put(y, 11, COLS - 11, text, ctui_attr(CTUI_PAIR_BODY, true));
	explicit_bzero(code, sizeof(code));
	explicit_bzero(text, sizeof(text));
}

static void draw_body(app *a)
{
	int rows = body_rows();

	if (rows <= 0)
		return;
	if (!a->has_store)
		draw_missing_store(a);
	else if (a->entry.open) {
		bool otp_entry = pass_gpd_entry_is_otp(&a->entry);
		pass_gpd_entry_draw(&a->entry, 1, 0, rows, COLS);
		if (rows > (otp_entry ? 2 : 3))
			draw_otp(a, otp_entry ? 3 : 4);
	} else if (!a->entries.count)
		ctui_put(2, 2, COLS - 2, "The store is empty.",
			 ctui_attr(CTUI_PAIR_MUTED, false));
	else
		pass_gpd_browse_draw(&a->browse, 1, 0, rows, COLS);
}

static void draw_dialog(app *a)
{
	char hint[192];

	curs_set(0);
	switch (a->dialog) {
	case DIALOG_GIT_INIT:
	case DIALOG_DELETE:
	case DIALOG_OVERWRITE:
		ctui_confirm_draw(&a->confirm);
		break;
	case DIALOG_ADD_NAME:
	case DIALOG_RENAME:
		curs_set(1);
		ctui_prompt_draw(&a->prompt);
		break;
	case DIALOG_PASSWORD:
	case DIALOG_RETYPE:
		pass_gpd_pinentry_draw(&a->secret, LINES, COLS);
		break;
	case DIALOG_SHARE:
		pass_gpd_sharedlg_draw(&a->share, a->config->qr_graphics,
				       time(NULL), LINES, COLS);
		break;
	case DIALOG_EDIT:
		snprintf(hint, sizeof(hint), "%s saves, Esc cancels",
			 a->config->bindings[PASS_GPD_ACT_SAVE].label);
		pass_gpd_editdlg_draw(&a->editor, hint, LINES, COLS);
		break;
	case DIALOG_OTP_NAME:
		curs_set(1);
		ctui_prompt_draw(&a->prompt);
		break;
	case DIALOG_OTP_URI:
		pass_gpd_otpdlg_draw(&a->otp, LINES, COLS);
		break;
	case DIALOG_NONE:
		break;
	}
}

static void draw(app *a)
{
	bool unicode = ctui_theme_unicode();
	/* The trailing space keeps the cell of the divider. */
	ctui_tabbar bar = {.brand =
			       unicode ? BRAND_UNICODE " " : BRAND_ASCII " "};
	char context[64] = "";
	ctui_segment left[3] = {{"pass-gpd", CTUI_TONE_DARK, true}};
	size_t count = 1;
	const ctui_segment right[] = {
	    {PASS_GPD_VERSION, CTUI_TONE_DARK, false}};

	if (a->has_store && !a->entry.open) {
		snprintf(context, sizeof(context), "%zu/%zu", a->browse.count,
			 a->entries.count);
		left[count++] = (ctui_segment){context, CTUI_TONE_IDLE, false};
	}
	if (a->message[0])
		left[count++] =
		    (ctui_segment){a->message, a->message_tone, false};
	ctui_style_begin(&a->config->style);
	erase();
	if (LINES > 0) {
		ctui_tabbar_draw(0, &bar);
		draw_brand(unicode ? BRAND_UNICODE : BRAND_ASCII);
	}
	draw_body(a);
	if (LINES > 1)
		ctui_statusbar_draw(LINES - 1, left, count, right, 1);
	draw_dialog(a);
	pass_gpd_help_draw(&a->help);
	if (a->pinentry)
		pass_gpd_pinentry_draw(a->pinentry, LINES, COLS);
	ctui_style_end();
	refresh();
	ctui_image_flush(NULL);
}

static void load_entries(app *a)
{
	char error[512];

	pass_gpd_store_list_free(&a->entries);
	if (!pass_gpd_store_entries(&a->store, &a->entries, error,
				    sizeof(error)))
		say(a, CTUI_TONE_BAD, error);
	if (!pass_gpd_browse_set(&a->browse, &a->entries))
		say(a, CTUI_TONE_BAD, "out of memory");
}

/* Leaves the screen to the pinentry of gpg-agent, and takes it back. */
static void suspend(void)
{
	def_prog_mode();
	endwin();
}

static void resume(void)
{
	reset_prog_mode();
	clearok(stdscr, true);
	refresh();
}

/* The suspend hook of gpg, around a signature asked by the pinentry of
 * gpg-agent. */
static void suspended(void *data, bool on)
{
	(void)data;
	if (on)
		suspend();
	else
		resume();
}

/* Decrypts path; the pinentry of gpg-agent gets the terminal when it is
 * the one asking. */
static bool decrypt(app *a, const char *path, pass_gpd_secret *text,
		    char *error, size_t cap)
{
	bool fell_back = pass_gpd_gpg_check_loopback(&a->gpg);
	bool agent = a->gpg.mode == PASS_GPD_GPG_PINENTRY_GPG;

	if (agent)
		suspend();
	bool ok = pass_gpd_gpg_decrypt(&a->gpg, path, text, error, cap);
	if (agent)
		resume();
	else if (a->gpg.fell_back != fell_back)
		clearok(stdscr, true); /* its pinentry drew over the screen */
	return ok;
}

/* Decrypts the entry name into an entry; false with a message. */
static bool decrypt_entry(app *a, const char *name, pass_gpd_entry *entry)
{
	char path[PASS_GPD_STORE_PATH_MAX], error[512];
	pass_gpd_secret text;

	if (!a->has_gpg) {
		say(a, CTUI_TONE_BAD, "gpg is not available");
		return false;
	}
	if (!pass_gpd_store_path(&a->store, name, path, sizeof(path))) {
		say(a, CTUI_TONE_BAD, "invalid entry name");
		return false;
	}
	bool ok = decrypt(a, path, &text, error, sizeof(error));
	if (a->gpg.fell_back && !a->told_fallback) {
		a->told_fallback = true;
		say(a, CTUI_TONE_BUSY,
		    "gpg-agent refused the internal pinentry and used its own");
	}
	if (!ok) {
		say(a, CTUI_TONE_BAD, a->gpg.cancelled ? "Cancelled" : error);
		return false;
	}
	pass_gpd_entry_open(entry, name, &text);
	return true;
}

/* The decryption of the vault, for a re-encryption. */
static bool vault_decrypt(void *data, const char *path, pass_gpd_secret *out,
			  char *error, size_t cap)
{
	return decrypt(data, path, out, error, cap);
}

static void open_entry(app *a, const char *name)
{
	decrypt_entry(a, name, &a->entry);
}

static double now_seconds(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}

/* Copies a secret of the entry name (what: "password", ...). */
static void copy(app *a, const char *name, const char *what, const char *text,
		 size_t len)
{
	unsigned timeout = a->config->clipboard_timeout;
	char message[PASS_GPD_STORE_PATH_MAX + 128];

	fflush(stdout); /* curses output first: OSC 52 may follow it */
	unsigned done = pass_gpd_clipboard_copy(
	    text, len, timeout, STDOUT_FILENO, "/proc/self/exe");
	if (!done) {
		say(a, CTUI_TONE_BAD, "Cannot copy: no clipboard");
		return;
	}
	if ((done & PASS_GPD_CLIPBOARD_TERMINAL) && timeout)
		a->clear_terminal_at = now_seconds() + timeout;
	if (timeout)
		snprintf(message, sizeof(message),
			 "Copied the %s of %s, cleared in %u s", what, name,
			 timeout);
	else
		snprintf(message, sizeof(message), "Copied the %s of %s", what,
			 name);
	say(a, CTUI_TONE_OK, message);
}

static void copy_password(app *a, const pass_gpd_entry *entry)
{
	size_t len;
	const char *password = pass_gpd_entry_password(entry, &len);

	copy(a, entry->name, "password", password, len);
}

static void copy_otp(app *a, pass_gpd_entry *entry);

/* The copy action: the password, or the OTP code of an OTP entry. */
static void copy_secret(app *a, pass_gpd_entry *entry)
{
	if (pass_gpd_entry_is_otp(entry))
		copy_otp(a, entry);
	else
		copy_password(a, entry);
}

/* Copies the secret of an entry of the list, decrypted for the copy. */
static void copy_listed(app *a, const char *name)
{
	pass_gpd_entry entry = {0};

	if (decrypt_entry(a, name, &entry))
		copy_secret(a, &entry);
	pass_gpd_entry_close(&entry);
}

/* Clears the terminal clipboard once its time is up (or now). */
static void clear_terminal(app *a, bool now)
{
	if (a->clear_terminal_at <= 0 ||
	    (!now && now_seconds() < a->clear_terminal_at))
		return;
	a->clear_terminal_at = 0;
	fflush(stdout);
	pass_gpd_clipboard_osc52(STDOUT_FILENO, "", 0,
				 pass_gpd_clipboard_in_tmux());
	say(a, CTUI_TONE_INFO, "Clipboard cleared");
}

/* Milliseconds getch() may wait before something changes on its own, or
 * -1 to wait for a key. */
static int next_tick(const app *a)
{
	int wait = -1;
	pass_gpd_otp otp;

	if (a->clear_terminal_at > 0) {
		double left = a->clear_terminal_at - now_seconds();
		wait = left <= 0 ? 0 : (int)(left * 1000) + 1;
	}
	/* A share running: its server is polled, its countdown redrawn. */
	if (a->dialog == DIALOG_SHARE && a->share.running &&
	    a->share.state == PASS_GPD_SHARE_RUNNING &&
	    (wait < 0 || wait > SHARE_POLL_MS))
		wait = SHARE_POLL_MS;
	/* A TOTP code on the screen: redrawn at every second. */
	if (entry_otp(&a->entry, &otp)) {
		if (otp.type == PASS_GPD_OTP_TOTP) {
			struct timespec t;
			clock_gettime(CLOCK_REALTIME, &t);
			int next = 1000 - (int)(t.tv_nsec / 1000000);
			if (wait < 0 || next < wait)
				wait = next;
		}
		pass_gpd_otp_wipe(&otp);
	}
	return wait;
}

static void tick(app *a)
{
	clear_terminal(a, false);
}

static void entry_key(app *a, int key, pass_gpd_action action)
{
	int rows = pass_gpd_entry_rows(body_rows());

	if (action == PASS_GPD_ACT_REVEAL && pass_gpd_entry_is_otp(&a->entry))
		say(a, CTUI_TONE_INFO,
		    "An OTP entry has no password to reveal");
	else if (action == PASS_GPD_ACT_REVEAL)
		a->entry.revealed = !a->entry.revealed;
	else if (action == PASS_GPD_ACT_COPY)
		copy_secret(a, &a->entry);
	else if (action == PASS_GPD_ACT_OTP)
		copy_otp(a, &a->entry);
	else if (key == KEY_ESC)
		pass_gpd_entry_close(&a->entry);
	else if (key == KEY_UP)
		pass_gpd_entry_scroll(&a->entry, -1, rows);
	else if (key == KEY_DOWN)
		pass_gpd_entry_scroll(&a->entry, 1, rows);
	else if (key == KEY_PPAGE)
		pass_gpd_entry_scroll(&a->entry, -rows, rows);
	else if (key == KEY_NPAGE)
		pass_gpd_entry_scroll(&a->entry, rows, rows);
}

static void list_key(app *a, int key, pass_gpd_action action)
{
	const char *selected = pass_gpd_browse_selected(&a->browse);

	if (!a->has_store)
		return;
	if (action == PASS_GPD_ACT_OPEN) {
		if (selected)
			open_entry(a, selected);
	} else if (action == PASS_GPD_ACT_COPY) {
		if (selected)
			copy_listed(a, selected);
	} else if (action == PASS_GPD_ACT_OTP) {
		pass_gpd_entry entry = {0};
		if (selected && decrypt_entry(a, selected, &entry))
			copy_otp(a, &entry);
		pass_gpd_entry_close(&entry);
	} else if (action == PASS_GPD_ACT_FILTER) {
		pass_gpd_browse_filter(&a->browse);
	} else {
		pass_gpd_browse_key(
		    &a->browse, key,
		    pass_gpd_browse_rows(&a->browse, body_rows()));
	}
}

/* An empty secret of cap bytes, locked in memory when possible. */
static bool secret_alloc(pass_gpd_secret *out, size_t cap)
{
	memset(out, 0, sizeof(*out));
	out->data = calloc(1, cap);
	if (!out->data)
		return false;
	out->cap = cap;
	out->locked = mlock(out->data, out->cap) == 0;
	return true;
}

/* A secret of len bytes holding a copy of text, for the entry view. */
static bool secret_copy(pass_gpd_secret *out, const char *text, size_t len)
{
	if (!secret_alloc(out, len + 1))
		return false;
	memcpy(out->data, text, len);
	out->data[len] = '\0';
	out->len = len;
	return true;
}

/* Lists the entries again, selecting name (NULL: keep the selection). */
static void reload(app *a, const char *name)
{
	char keep[PASS_GPD_STORE_PATH_MAX] = "";
	const char *selected = pass_gpd_browse_selected(&a->browse);

	if (name)
		snprintf(keep, sizeof(keep), "%s", name);
	else if (selected)
		snprintf(keep, sizeof(keep), "%s", selected);
	load_entries(a);
	if (keep[0])
		pass_gpd_browse_select(&a->browse, keep);
}

/* Shows the entry name with text, as just written. */
static void show_written(app *a, const char *name, const char *text, size_t len)
{
	pass_gpd_secret secret;

	reload(a, name);
	if (secret_copy(&secret, text, len))
		pass_gpd_entry_open(&a->entry, name, &secret);
}

static void close_dialog(app *a)
{
	if (a->dialog == DIALOG_PASSWORD || a->dialog == DIALOG_RETYPE)
		pass_gpd_pinentry_cancel(&a->secret);
	if (a->dialog == DIALOG_EDIT)
		pass_gpd_editdlg_close(&a->editor);
	if (a->dialog == DIALOG_OTP_URI)
		pass_gpd_otpdlg_cancel(&a->otp);
	if (a->dialog == DIALOG_SHARE) {
		pass_gpd_sharedlg_close(&a->share);
		pass_gpd_entry_close(&a->share_entry);
		explicit_bzero(a->share_text, sizeof(a->share_text));
	}
	explicit_bzero(a->password, sizeof(a->password));
	explicit_bzero(a->retype, sizeof(a->retype));
	explicit_bzero(a->otp_uri, sizeof(a->otp_uri));
	a->dialog = DIALOG_NONE;
}

static void ask(app *a, dialog d, const char *question, const char *name)
{
	a->dialog = d;
	ctui_confirm_init(&a->confirm, question, name);
}

static void ask_name(app *a, dialog d, const char *label, const char *value)
{
	a->dialog = d;
	snprintf(a->name, sizeof(a->name), "%s", value);
	ctui_prompt_init(&a->prompt, label, a->name, sizeof(a->name));
	a->prompt.used = strlen(a->name);
}

static void ask_password(app *a, const char *error)
{
	char label[PASS_GPD_STORE_PATH_MAX + 96];

	snprintf(label, sizeof(label),
		 "Password of %s; leave it empty to generate %u characters",
		 a->target, a->config->generate_length);
	a->dialog = DIALOG_PASSWORD;
	pass_gpd_pinentry_open(&a->secret, "New password", label, error,
			       a->password, sizeof(a->password));
}

/* Writes the new entry a->target with its password. */
static void add_entry(app *a, bool generated)
{
	char error[1024], message[PASS_GPD_STORE_PATH_MAX + 32];
	size_t len = strlen(a->password);

	if (len + 1 >= sizeof(a->password)) {
		close_dialog(a);
		say(a, CTUI_TONE_BAD, "the password is too long");
		return;
	}
	a->password[len] = '\n';
	if (!pass_gpd_vault_write(&a->vault, a->target, a->password, len + 1,
				  generated ? PASS_GPD_GIT_ADD_GENERATED
					    : PASS_GPD_GIT_ADD_GIVEN,
				  error, sizeof(error))) {
		close_dialog(a);
		reload(a, a->target);
		say(a, CTUI_TONE_BAD, error);
		return;
	}
	show_written(a, a->target, a->password, len + 1);
	close_dialog(a);
	snprintf(message, sizeof(message), "Added %s", a->target);
	say(a, CTUI_TONE_OK, message);
}

static void password_given(app *a)
{
	if (a->password[0]) {
		a->dialog = DIALOG_RETYPE;
		pass_gpd_pinentry_open(&a->secret, "New password",
				       "Retype the password", NULL, a->retype,
				       sizeof(a->retype));
		return;
	}
	if (!pass_gpd_generate(a->password, sizeof(a->password),
			       a->config->generate_length,
			       a->config->generate_symbols)) {
		close_dialog(a);
		say(a, CTUI_TONE_BAD, "cannot generate a password");
		return;
	}
	add_entry(a, true);
}

static void password_retyped(app *a)
{
	if (strcmp(a->password, a->retype) != 0) {
		explicit_bzero(a->retype, sizeof(a->retype));
		ask_password(a, "The passwords do not match, try again.");
		return;
	}
	add_entry(a, false);
}

static void rename_entry(app *a, const char *to, bool force)
{
	char error[1024], message[2 * PASS_GPD_STORE_PATH_MAX + 32];

	if (!pass_gpd_vault_move(&a->vault, a->target, to, force, error,
				 sizeof(error))) {
		reload(a, NULL);
		say(a, CTUI_TONE_BAD, a->gpg.cancelled ? "Cancelled" : error);
		return;
	}
	if (a->entry.open && !strcmp(a->entry.name, a->target))
		snprintf(a->entry.name, sizeof(a->entry.name), "%s", to);
	reload(a, to);
	snprintf(message, sizeof(message), "Renamed %s to %s", a->target, to);
	say(a, CTUI_TONE_OK, message);
}

static void delete_entry(app *a)
{
	char error[1024], message[PASS_GPD_STORE_PATH_MAX + 32];

	if (!pass_gpd_vault_remove(&a->vault, a->target, error,
				   sizeof(error))) {
		say(a, CTUI_TONE_BAD, error);
		return;
	}
	if (a->entry.open && !strcmp(a->entry.name, a->target))
		pass_gpd_entry_close(&a->entry);
	reload(a, NULL);
	snprintf(message, sizeof(message), "Deleted %s", a->target);
	say(a, CTUI_TONE_OK, message);
}

/* Asks the otpauth:// URI of the OTP secret of the entry name. */
static void ask_otp_uri(app *a, const char *name)
{
	char label[PASS_GPD_STORE_PATH_MAX + 96];

	snprintf(a->target, sizeof(a->target), "%s", name);
	if (pass_gpd_vault_exists(&a->vault, name))
		snprintf(label, sizeof(label),
			 "otpauth:// URI of %s; its password is kept", name);
	else
		snprintf(label, sizeof(label),
			 "otpauth:// URI of the new OTP entry %s", name);
	a->dialog = DIALOG_OTP_URI;
	pass_gpd_otpdlg_open(&a->otp, "Add an OTP secret", label, a->otp_uri,
			     sizeof(a->otp_uri));
}

/* The text of a->target with the URI typed as its OTP secret, like pass
 * otp insert for a new entry and pass otp append for an existing one;
 * false with a message. */
static bool otp_text(app *a, bool exists, pass_gpd_secret *out,
		     pass_gpd_git_change *change)
{
	pass_gpd_entry old = {0};
	const pass_gpd_entry *from = &old;
	bool replaced;

	if (exists && a->entry.open && !strcmp(a->entry.name, a->target))
		from = &a->entry;
	else if (exists && !decrypt_entry(a, a->target, &old))
		return false;
	const char *text = exists ? from->text.data : "";
	size_t len = exists ? from->text.len : 0;
	size_t need =
	    pass_gpd_otp_set(text, len, a->otp_uri, NULL, 0, &replaced);
	bool ok = secret_alloc(out, need + 1);
	if (ok) {
		pass_gpd_otp_set(text, len, a->otp_uri, out->data, out->cap,
				 &replaced);
		out->len = need;
		*change = !exists    ? PASS_GPD_GIT_OTP_ADD
			  : replaced ? PASS_GPD_GIT_OTP_REPLACE
				     : PASS_GPD_GIT_OTP_APPEND;
	} else {
		say(a, CTUI_TONE_BAD, "out of memory");
	}
	pass_gpd_entry_close(&old);
	return ok;
}

/* Writes the URI typed as the OTP secret of a->target. */
static void add_otp(app *a)
{
	char error[1024], message[PASS_GPD_STORE_PATH_MAX + 64];
	bool exists = pass_gpd_vault_exists(&a->vault, a->target);
	pass_gpd_git_change change = PASS_GPD_GIT_OTP_ADD;
	pass_gpd_secret text;

	if (!otp_text(a, exists, &text, &change)) {
		close_dialog(a);
		return;
	}
	close_dialog(a);
	if (!pass_gpd_vault_write(&a->vault, a->target, text.data, text.len,
				  change, error, sizeof(error))) {
		pass_gpd_secret_free(&text);
		reload(a, a->target);
		say(a, CTUI_TONE_BAD, a->gpg.cancelled ? "Cancelled" : error);
		return;
	}
	show_written(a, a->target, text.data, text.len);
	pass_gpd_secret_free(&text);
	snprintf(message, sizeof(message),
		 change == PASS_GPD_GIT_OTP_ADD ? "Added the OTP entry %s"
		 : change == PASS_GPD_GIT_OTP_REPLACE
		     ? "Replaced the OTP secret of %s"
		     : "Added the OTP secret to %s",
		 a->target);
	say(a, CTUI_TONE_OK, message);
}

/* The new name typed for an add or a rename. */
static void name_given(app *a, dialog d)
{
	char name[PASS_GPD_STORE_PATH_MAX];

	snprintf(name, sizeof(name), "%s", a->name);
	a->dialog = DIALOG_NONE;
	if (!pass_gpd_store_valid_name(name)) {
		say(a, CTUI_TONE_BAD, "Invalid entry name");
		return;
	}
	if (d == DIALOG_RENAME && !strcmp(name, a->target))
		return;
	if (d == DIALOG_OTP_NAME) {
		ask_otp_uri(a, name);
		return;
	}
	a->pending = d == DIALOG_ADD_NAME ? PENDING_ADD : PENDING_RENAME;
	if (pass_gpd_vault_exists(&a->vault, name)) {
		/* The name waits in a->name for the answer. */
		snprintf(a->name, sizeof(a->name), "%s", name);
		ask(a, DIALOG_OVERWRITE, "Replace the existing entry?",
		    a->name);
		return;
	}
	if (a->pending == PENDING_ADD) {
		snprintf(a->target, sizeof(a->target), "%s", name);
		ask_password(a, NULL);
	} else {
		rename_entry(a, name, false);
	}
}

static void save_edit(app *a)
{
	char error[1024], message[PASS_GPD_STORE_PATH_MAX + 32];
	size_t len;
	const char *text = pass_gpd_editdlg_text(&a->editor, &len);

	if (!a->editor.area.modified) {
		close_dialog(a);
		return;
	}
	if (!pass_gpd_vault_write(&a->vault, a->target, text, len,
				  PASS_GPD_GIT_EDIT, error, sizeof(error))) {
		say(a, CTUI_TONE_BAD, error);
		return; /* the editor stays open with the changes */
	}
	show_written(a, a->target, text, len);
	close_dialog(a);
	snprintf(message, sizeof(message), "Saved %s", a->target);
	say(a, CTUI_TONE_OK, message);
}

/* The answer to the open confirmation. */
static void answer(app *a, bool yes)
{
	char error[1024];
	dialog d = a->dialog;

	a->dialog = DIALOG_NONE;
	if (!yes)
		return;
	if (d == DIALOG_GIT_INIT) {
		bool ok =
		    pass_gpd_git_init(a->store.dir, a->has_gpg ? &a->gpg : NULL,
				      error, sizeof(error));
		if (ok) {
			a->vault.git = true;
			say(a, CTUI_TONE_OK,
			    "The store is now a git repository");
		} else {
			say(a, CTUI_TONE_BAD, error);
		}
	} else if (d == DIALOG_DELETE) {
		delete_entry(a);
	} else if (d == DIALOG_OVERWRITE && a->pending == PENDING_ADD) {
		snprintf(a->target, sizeof(a->target), "%s", a->name);
		ask_password(a, NULL);
	} else if (d == DIALOG_OVERWRITE) {
		char to[PASS_GPD_STORE_PATH_MAX];
		snprintf(to, sizeof(to), "%s", a->name);
		rename_entry(a, to, true);
	}
}

static void start_share(app *a);

/* The result of a dialog, after a key or a click. */
static void dialog_result(app *a, ctui_dialog_result r)
{
	dialog d = a->dialog;

	if (r == CTUI_DIALOG_OPEN)
		return;
	switch (d) {
	case DIALOG_GIT_INIT:
	case DIALOG_DELETE:
	case DIALOG_OVERWRITE:
		answer(a, r == CTUI_DIALOG_ACCEPTED);
		break;
	case DIALOG_ADD_NAME:
	case DIALOG_RENAME:
	case DIALOG_OTP_NAME:
		if (r == CTUI_DIALOG_ACCEPTED)
			name_given(a, d);
		else
			a->dialog = DIALOG_NONE;
		break;
	case DIALOG_OTP_URI:
		if (r == CTUI_DIALOG_ACCEPTED)
			add_otp(a);
		else
			close_dialog(a);
		break;
	case DIALOG_PASSWORD:
		if (r == CTUI_DIALOG_ACCEPTED)
			password_given(a);
		else
			close_dialog(a);
		break;
	case DIALOG_RETYPE:
		if (r == CTUI_DIALOG_ACCEPTED)
			password_retyped(a);
		else
			close_dialog(a);
		break;
	case DIALOG_EDIT:
		close_dialog(a);
		break;
	case DIALOG_SHARE:
		if (r == CTUI_DIALOG_ACCEPTED)
			start_share(a);
		else
			close_dialog(a);
		break;
	case DIALOG_NONE:
		break;
	}
}

static void dialog_key(app *a, int key)
{
	ctui_dialog_result r = CTUI_DIALOG_OPEN;

	switch (a->dialog) {
	case DIALOG_GIT_INIT:
	case DIALOG_DELETE:
	case DIALOG_OVERWRITE:
		r = ctui_confirm_key(&a->confirm, key);
		break;
	case DIALOG_ADD_NAME:
	case DIALOG_RENAME:
	case DIALOG_OTP_NAME:
		r = ctui_prompt_key(&a->prompt, key);
		break;
	case DIALOG_OTP_URI:
		r = pass_gpd_otpdlg_key(&a->otp, key);
		break;
	case DIALOG_PASSWORD:
	case DIALOG_RETYPE:
		r = pass_gpd_pinentry_key(&a->secret, key);
		break;
	case DIALOG_EDIT:
		if (pass_gpd_config_action(a->config, key) ==
		    PASS_GPD_ACT_SAVE) {
			save_edit(a);
			return;
		}
		r = pass_gpd_editdlg_key(&a->editor, key, LINES, COLS);
		break;
	case DIALOG_SHARE:
		r = pass_gpd_sharedlg_key(&a->share, key);
		break;
	case DIALOG_NONE:
		break;
	}
	dialog_result(a, r);
}

static void dialog_mouse(app *a, const MEVENT *event)
{
	bool press = event->bstate & (BUTTON1_PRESSED | BUTTON1_CLICKED);
	ctui_dialog_result r = CTUI_DIALOG_OPEN;
	int hit;

	switch (a->dialog) {
	case DIALOG_GIT_INIT:
	case DIALOG_DELETE:
	case DIALOG_OVERWRITE:
		hit = press ? ctui_confirm_hit(&a->confirm, LINES, COLS,
					       event->y, event->x)
			    : -1;
		if (hit >= 0)
			r = hit == 1 ? CTUI_DIALOG_ACCEPTED
				     : CTUI_DIALOG_CANCELLED;
		break;
	case DIALOG_ADD_NAME:
	case DIALOG_RENAME:
	case DIALOG_OTP_NAME:
		if (press && ctui_prompt_close_hit(&a->prompt, LINES, COLS,
						   event->y, event->x))
			r = CTUI_DIALOG_CANCELLED;
		break;
	case DIALOG_OTP_URI:
		r = pass_gpd_otpdlg_mouse(&a->otp, event->y, event->x,
					  event->bstate, LINES, COLS);
		break;
	case DIALOG_PASSWORD:
	case DIALOG_RETYPE:
		r = pass_gpd_pinentry_mouse(&a->secret, event->y, event->x,
					    event->bstate, LINES, COLS);
		break;
	case DIALOG_EDIT:
		r = pass_gpd_editdlg_mouse(&a->editor, event->y, event->x,
					   event->bstate, LINES, COLS);
		break;
	case DIALOG_SHARE:
		r = pass_gpd_sharedlg_mouse(&a->share, event->y, event->x,
					    event->bstate, LINES, COLS);
		break;
	case DIALOG_NONE:
		break;
	}
	dialog_result(a, r);
}

/*
 * The next HOTP code of entry, like pass otp: its counter is incremented
 * in the file (re-encrypted and committed), then the code of the new
 * counter is made. The entry gets the new text.
 */
static bool next_hotp(app *a, pass_gpd_entry *entry, char *code, size_t cap)
{
	char error[1024];
	size_t size = entry->text.len + 32;
	pass_gpd_secret text;
	pass_gpd_otp otp;

	if (!secret_alloc(&text, size)) {
		say(a, CTUI_TONE_BAD, "out of memory");
		return false;
	}
	if (!pass_gpd_otp_increment(entry->text.data, text.data, size)) {
		pass_gpd_secret_free(&text);
		say(a, CTUI_TONE_BAD, "cannot increment the HOTP counter");
		return false;
	}
	text.len = strlen(text.data);
	if (!pass_gpd_vault_write(&a->vault, entry->name, text.data, text.len,
				  PASS_GPD_GIT_HOTP, error, sizeof(error))) {
		pass_gpd_secret_free(&text);
		say(a, CTUI_TONE_BAD, error);
		return false;
	}
	bool revealed = entry->revealed;
	char name[PASS_GPD_STORE_PATH_MAX];
	snprintf(name, sizeof(name), "%s", entry->name);
	pass_gpd_entry_open(entry, name, &text);
	entry->revealed = revealed;
	bool ok = entry_otp(entry, &otp) &&
		  pass_gpd_otp_code(&otp, time(NULL), code, cap);
	pass_gpd_otp_wipe(&otp);
	return ok;
}

/* The current code of the entry, a new one for HOTP. */
static bool otp_code(app *a, pass_gpd_entry *entry, char *code, size_t cap)
{
	pass_gpd_otp otp;

	if (!entry_otp(entry, &otp)) {
		say(a, CTUI_TONE_BAD, "The entry has no otpauth:// line");
		return false;
	}
	bool totp = otp.type == PASS_GPD_OTP_TOTP;
	bool ok = totp && pass_gpd_otp_code(&otp, time(NULL), code, cap);
	pass_gpd_otp_wipe(&otp);
	if (totp)
		return ok;
	if (!next_hotp(a, entry, code, cap))
		return false;
	snprintf(a->hotp_name, sizeof(a->hotp_name), "%s", entry->name);
	snprintf(a->hotp_code, sizeof(a->hotp_code), "%s", code);
	return true;
}

static void copy_otp(app *a, pass_gpd_entry *entry)
{
	char code[PASS_GPD_OTP_DIGITS_MAX + 1];

	if (otp_code(a, entry, code, sizeof(code)))
		copy(a, entry->name, "OTP code", code, strlen(code));
	explicit_bzero(code, sizeof(code));
}

/* What the phone gets, made when it asks: the OTP code is current then. */
static const char *share_content(void *data)
{
	app *a = data;
	size_t len;
	const char *password;

	explicit_bzero(a->share_text, sizeof(a->share_text));
	if (pass_gpd_sharedlg_choice(&a->share) == PASS_GPD_SHARE_OTP) {
		if (!otp_code(a, &a->share_entry, a->share_text,
			      sizeof(a->share_text)))
			return NULL;
		/* A HOTP counter changed: the open entry shows it. */
		if (a->entry.open &&
		    !strcmp(a->entry.name, a->share_entry.name)) {
			pass_gpd_secret text;
			bool revealed = a->entry.revealed;
			if (secret_copy(&text, a->share_entry.text.data,
					a->share_entry.text.len)) {
				pass_gpd_entry_open(&a->entry,
						    a->share_entry.name, &text);
				a->entry.revealed = revealed;
			}
		}
		return a->share_text;
	}
	password = pass_gpd_entry_password(&a->share_entry, &len);
	if (pass_gpd_entry_is_otp(&a->share_entry) ||
	    len >= sizeof(a->share_text))
		return NULL;
	memcpy(a->share_text, password, len);
	return a->share_text;
}

static void start_share(app *a)
{
	const char *address = a->config->share_address;

	pass_gpd_sharedlg_start(&a->share, address[0] ? address : NULL,
				a->config->share_ttl, share_content, a);
}

/* Opens the share dialog on the entry name. */
static void open_share(app *a, const char *name)
{
	pass_gpd_otp otp;
	pass_gpd_secret text;

	if (a->entry.open && !strcmp(a->entry.name, name)) {
		if (!secret_copy(&text, a->entry.text.data, a->entry.text.len))
			return;
		pass_gpd_entry_open(&a->share_entry, name, &text);
	} else if (!decrypt_entry(a, name, &a->share_entry)) {
		return;
	}
	bool has_otp = entry_otp(&a->share_entry, &otp);
	pass_gpd_otp_wipe(&otp);
	/* An OTP entry has no password. */
	bool has_password = !pass_gpd_entry_is_otp(&a->share_entry);
	if (!has_password && !has_otp) {
		pass_gpd_entry_close(&a->share_entry);
		say(a, CTUI_TONE_BAD, "The entry has nothing to share");
		return;
	}
	pass_gpd_sharedlg_open(&a->share, name, has_password, has_otp);
	a->dialog = DIALOG_SHARE;
}

/* Serves the phone and wipes what it got once the share is over. */
static void step_share(app *a)
{
	if (a->dialog != DIALOG_SHARE || !a->share.running)
		return;
	if (pass_gpd_sharedlg_step(&a->share, time(NULL)) !=
	    PASS_GPD_SHARE_RUNNING)
		explicit_bzero(a->share_text, sizeof(a->share_text));
}

/* The entry an action applies to: the open one, else the selected one. */
static const char *target(app *a)
{
	if (a->entry.open)
		return a->entry.name;
	return pass_gpd_browse_selected(&a->browse);
}

static void start_edit(app *a)
{
	const char *name = target(a);
	char title[PASS_GPD_STORE_PATH_MAX + 8];

	if (!name)
		return;
	snprintf(a->target, sizeof(a->target), "%s", name);
	if (!a->entry.open && !decrypt_entry(a, a->target, &a->entry))
		return;
	snprintf(title, sizeof(title), "Edit %s", a->target);
	if (!pass_gpd_editdlg_open(&a->editor, title, a->entry.text.data,
				   a->entry.text.len)) {
		say(a, CTUI_TONE_BAD, "out of memory");
		return;
	}
	a->dialog = DIALOG_EDIT;
}

/* The actions that change the store; true when action was one. */
static bool change_key(app *a, pass_gpd_action action)
{
	const char *name = target(a);

	switch (action) {
	case PASS_GPD_ACT_ADD:
		ask_name(a, DIALOG_ADD_NAME, "Name of the new entry", "");
		return true;
	case PASS_GPD_ACT_EDIT:
		start_edit(a);
		return true;
	case PASS_GPD_ACT_ADD_OTP:
		ask_name(a, DIALOG_OTP_NAME,
			 "Name of the entry of the OTP secret",
			 a->entry.open ? a->entry.name : "");
		return true;
	case PASS_GPD_ACT_RENAME:
		if (name) {
			snprintf(a->target, sizeof(a->target), "%s", name);
			ask_name(a, DIALOG_RENAME, "New name of the entry",
				 name);
		}
		return true;
	case PASS_GPD_ACT_SHARE:
		if (name)
			open_share(a, name);
		return true;
	case PASS_GPD_ACT_DELETE:
		if (name) {
			snprintf(a->target, sizeof(a->target), "%s", name);
			ask(a, DIALOG_DELETE, "Delete this entry?", a->target);
		}
		return true;
	default:
		return false;
	}
}

static void mouse(app *a)
{
	MEVENT event;

	/* One KEY_MOUSE can stand for several queued events. */
	while (getmouse(&event) == OK) {
		if (a->dialog != DIALOG_NONE) {
			dialog_mouse(a, &event);
		} else if (a->help.open) {
			pass_gpd_help_mouse(&a->help, event.y, event.x,
					    event.bstate, LINES, COLS);
		} else if (a->entry.open) {
			int rows = pass_gpd_entry_rows(body_rows());
			if (event.bstate & BUTTON4_PRESSED)
				pass_gpd_entry_scroll(&a->entry, -1, rows);
			else if (event.bstate & BUTTON5_PRESSED)
				pass_gpd_entry_scroll(&a->entry, 1, rows);
		} else if (a->has_store && event.y >= 1) {
			int rows =
			    pass_gpd_browse_rows(&a->browse, body_rows());
			if (event.y - 1 < rows &&
			    pass_gpd_browse_mouse(&a->browse, event.y - 1,
						  event.bstate, rows)) {
				const char *name =
				    pass_gpd_browse_selected(&a->browse);
				if (name)
					open_entry(a, name);
			}
		}
	}
}

/* Returns false when the user quits. */
static bool key_pressed(app *a, int key)
{
	pass_gpd_action action = pass_gpd_config_action(a->config, key);

	a->message[0] = '\0';
	if (a->dialog != DIALOG_NONE) {
		dialog_key(a, key);
		return true;
	}
	if (a->help.open) {
		pass_gpd_help_key(&a->help, key, LINES, COLS);
		return true;
	}
	if (a->browse.filtering && !a->entry.open) {
		pass_gpd_browse_filter_key(&a->browse, key);
		return true;
	}
	if (action == PASS_GPD_ACT_HELP)
		pass_gpd_help_open(&a->help);
	else if (action == PASS_GPD_ACT_QUIT)
		return false;
	else if (a->has_store && change_key(a, action))
		return true;
	else if (a->entry.open)
		entry_key(a, key, action);
	else
		list_key(a, key, action);
	return true;
}

static int loop(app *a)
{
	for (;;) {
		draw(a);
		int wait = next_tick(a);
		timeout(wait);
		int key = getch();
		if (key == ERR && wait < 0)
			return 1;
		step_share(a);
		if (key == ERR) {
			tick(a);
		} else if (key == KEY_RESIZE) {
			ctui_image_pixels_reset();
			clearok(stdscr, true);
		} else if (key == KEY_MOUSE)
			mouse(a);
		else if (!key_pressed(a, key))
			return 0;
	}
}

/* The internal pinentry: asks the passphrase in a dialog over the screen,
 * until it is given or cancelled. */
static bool ask_passphrase(void *data, const char *uid_hint, const char *info,
			   bool previous_was_bad, char *out, size_t cap)
{
	app *a = data;
	pass_gpd_pinentry dialog;
	char label[320];
	ctui_dialog_result result = CTUI_DIALOG_OPEN;

	(void)info;
	pass_gpd_pinentry_describe(uid_hint, label, sizeof(label));
	pass_gpd_pinentry_open(
	    &dialog, "Passphrase", label,
	    previous_was_bad ? "Wrong passphrase, try again." : NULL, out, cap);
	a->pinentry = &dialog;
	timeout(-1);
	while (result == CTUI_DIALOG_OPEN) {
		draw(a);
		int key = getch();
		MEVENT event;
		if (key == ERR) {
			pass_gpd_pinentry_cancel(&dialog);
			result = CTUI_DIALOG_CANCELLED;
		} else if (key == KEY_RESIZE) {
			clearok(stdscr, true);
		} else if (key == KEY_MOUSE) {
			while (result == CTUI_DIALOG_OPEN &&
			       getmouse(&event) == OK)
				result = pass_gpd_pinentry_mouse(
				    &dialog, event.y, event.x, event.bstate,
				    LINES, COLS);
		} else {
			result = pass_gpd_pinentry_key(&dialog, key);
		}
	}
	a->pinentry = NULL;
	draw(a);
	return result == CTUI_DIALOG_ACCEPTED;
}

static void start(app *a)
{
	char error[512];

	a->has_store = pass_gpd_store_open(&a->store, a->store_error,
					   sizeof(a->store_error));
	if (a->has_store)
		load_entries(a);
	mlock(a->password, sizeof(a->password));
	mlock(a->retype, sizeof(a->retype));
	mlock(a->share_text, sizeof(a->share_text));
	mlock(a->otp_uri, sizeof(a->otp_uri));
	a->vault = (pass_gpd_vault){.store = &a->store,
				    .gpg = &a->gpg,
				    .decrypt = vault_decrypt,
				    .data = a};
	if (a->has_store && a->config->git_enabled) {
		a->vault.git = pass_gpd_git_is_repo(a->store.dir);
		if (!a->vault.git)
			ask(a, DIALOG_GIT_INIT,
			    "The store is not a git repository. Initialise "
			    "one to record its changes?",
			    a->store.dir);
	}
	a->has_gpg = pass_gpd_gpg_init(&a->gpg, a->config->pinentry,
				       ask_passphrase, a, error, sizeof(error));
	if (!a->has_gpg)
		say(a, CTUI_TONE_BAD, error);
	a->gpg.suspend = suspended;
}

static void stop(app *a)
{
	close_dialog(a);
	clear_terminal(a, true);
	pass_gpd_entry_close(&a->entry);
	pass_gpd_browse_free(&a->browse);
	pass_gpd_store_list_free(&a->entries);
	if (a->has_gpg)
		pass_gpd_gpg_free(&a->gpg);
}

int pass_gpd_run(void)
{
	static pass_gpd_config config;
	static app a;
	char error[512];

	pass_gpd_gpg_harden();
	if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO)) {
		fputs("pass-gpd: an interactive terminal is required\n",
		      stderr);
		return 1;
	}
	if (!pass_gpd_config_load(&config, error, sizeof(error))) {
		fprintf(stderr, "pass-gpd: %s\n", error);
		return 1;
	}
	setlocale(LC_ALL, "");
	SCREEN *screen = newterm(NULL, stdout, stdin);
	if (!screen) {
		fputs("pass-gpd: cannot initialise the terminal\n", stderr);
		return 1;
	}
	bool ready =
	    raw() != ERR && noecho() != ERR && keypad(stdscr, true) != ERR;
	int status = 1;
	if (ready) {
		curs_set(0);
		set_escdelay(25);
		mouseinterval(0);
		mousemask(ALL_MOUSE_EVENTS, NULL);
		pass_gpd_config_apply(&config);
		pass_gpd_help_bind(&config);
		a.config = &config;
		start(&a);
		status = loop(&a);
		stop(&a);
		pass_gpd_help_bind(NULL);
	}
	endwin();
	delscreen(screen);
	if (!ready)
		fputs("pass-gpd: cannot configure the terminal\n", stderr);
	return status;
}
