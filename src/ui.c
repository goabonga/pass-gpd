/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Chris <goabonga@pm.me> */

#include "browse.h"
#include "clipboard.h"
#include "config.h"
#include "entry.h"
#include "gpg.h"
#include "help.h"
#include "pass-gpd.h"
#include "pinentry.h"
#include "store.h"
#include "vault.h"

#include <ctui/dialog.h>
#include <ctui/statusbar.h>
#include <ctui/tabbar.h>
#include <ctui/text.h>
#include <ctui/theme.h>
#include <curses.h>
#include <locale.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define BRAND_UNICODE "\xef\x80\xa3" /* a padlock (Nerd Fonts) */
#define BRAND_ASCII "[#]"

enum { KEY_ESC = 27 };

/* The dialog over the screen. */
typedef enum dialog {
	DIALOG_NONE,
	DIALOG_GIT_INIT, /* confirm: make the store a git repository */
} dialog;

typedef struct app {
	const pass_gpd_config *config;
	pass_gpd_store store;
	bool has_store;
	char store_error[512];
	pass_gpd_store_list entries;
	pass_gpd_browse browse;
	pass_gpd_entry entry;
	pass_gpd_gpg gpg;
	bool has_gpg;
	pass_gpd_help help;
	pass_gpd_vault vault;
	dialog dialog;
	ctui_confirm confirm;
	pass_gpd_pinentry *pinentry; /* the open passphrase dialog */
	bool told_fallback;
	double clear_terminal_at; /* when to clear the terminal clipboard */
	char message[256];
	ctui_tone message_tone;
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

static void draw_body(app *a)
{
	int rows = body_rows();

	if (rows <= 0)
		return;
	if (!a->has_store)
		draw_missing_store(a);
	else if (a->entry.open)
		pass_gpd_entry_draw(&a->entry, 1, 0, rows, COLS);
	else if (!a->entries.count)
		ctui_put(2, 2, COLS - 2, "The store is empty.",
			 ctui_attr(CTUI_PAIR_MUTED, false));
	else
		pass_gpd_browse_draw(&a->browse, 1, 0, rows, COLS);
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
	if (a->dialog != DIALOG_NONE)
		ctui_confirm_draw(&a->confirm);
	pass_gpd_help_draw(&a->help);
	if (a->pinentry)
		pass_gpd_pinentry_draw(a->pinentry, LINES, COLS);
	ctui_style_end();
	refresh();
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

/* Copies the password of an entry of the list, decrypted for the copy. */
static void copy_listed(app *a, const char *name)
{
	pass_gpd_entry entry = {0};

	if (decrypt_entry(a, name, &entry))
		copy_password(a, &entry);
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
	if (a->clear_terminal_at > 0) {
		double left = a->clear_terminal_at - now_seconds();
		return left <= 0 ? 0 : (int)(left * 1000) + 1;
	}
	return -1;
}

static void tick(app *a)
{
	clear_terminal(a, false);
}

static void entry_key(app *a, int key, pass_gpd_action action)
{
	int rows = pass_gpd_entry_rows(body_rows());

	if (action == PASS_GPD_ACT_REVEAL)
		a->entry.revealed = !a->entry.revealed;
	else if (action == PASS_GPD_ACT_COPY)
		copy_password(a, &a->entry);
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
	} else if (action == PASS_GPD_ACT_FILTER) {
		pass_gpd_browse_filter(&a->browse);
	} else {
		pass_gpd_browse_key(
		    &a->browse, key,
		    pass_gpd_browse_rows(&a->browse, body_rows()));
	}
}

/* The answer to the open dialog. */
static void answer(app *a, bool yes)
{
	char error[1024];
	dialog d = a->dialog;

	a->dialog = DIALOG_NONE;
	if (d == DIALOG_GIT_INIT && yes) {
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
	}
}

static void dialog_key(app *a, int key)
{
	ctui_dialog_result r = ctui_confirm_key(&a->confirm, key);

	if (r != CTUI_DIALOG_OPEN)
		answer(a, r == CTUI_DIALOG_ACCEPTED);
}

static void dialog_mouse(app *a, const MEVENT *event)
{
	if (!(event->bstate & (BUTTON1_PRESSED | BUTTON1_CLICKED)))
		return;
	int hit =
	    ctui_confirm_hit(&a->confirm, LINES, COLS, event->y, event->x);
	if (hit >= 0)
		answer(a, hit == 1);
}

static void ask(app *a, dialog d, const char *question, const char *name)
{
	a->dialog = d;
	ctui_confirm_init(&a->confirm, question, name);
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
		if (key == ERR)
			tick(a);
		else if (key == KEY_RESIZE)
			clearok(stdscr, true);
		else if (key == KEY_MOUSE)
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
	a->vault =
	    (pass_gpd_vault){.store = &a->store, .gpg = &a->gpg, .data = a};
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
