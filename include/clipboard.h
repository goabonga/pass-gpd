/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Chris <goabonga@pm.me> */

#ifndef PASS_GPD_CLIPBOARD_H
#define PASS_GPD_CLIPBOARD_H

#include <stdbool.h>
#include <stddef.h>

#define PASS_GPD_CLIPBOARD_MAX ((size_t)64 * 1024) /* bytes of a text */

/* Where a copy went, as flags; 0 when nowhere. */
#define PASS_GPD_CLIPBOARD_TERMINAL 1U /* an OSC 52 sequence to the tty */
#define PASS_GPD_CLIPBOARD_NATIVE 2U   /* a Wayland or X11 selection */

/*
 * Copies text (len bytes), without running any other program: with an
 * OSC 52 sequence written to tty when it is a terminal (-1: never),
 * wrapped in a tmux passthrough when $TMUX is set; then, when $WAYLAND_DISPLAY
 * or $DISPLAY is set, to the clipboard of the display, held by a process
 * started from self (the path of an executable that runs
 * pass_gpd_clipboard_daemon() for the option --clear-clipboard) until
 * timeout seconds (0: until another copy) or until another program
 * takes the clipboard. Returns the flags of what was done. The terminal
 * clipboard is cleared by the caller (pass_gpd_clipboard_osc52() with an
 * empty text).
 */
unsigned pass_gpd_clipboard_copy(const char *text, size_t len, unsigned timeout,
				 int tty, const char *self);

/* Whether the terminal is a tmux pane ($TMUX set). */
bool pass_gpd_clipboard_in_tmux(void);

/*
 * Writes the OSC 52 sequence setting the clipboard of the terminal to
 * text on fd (an empty text clears it); with tmux, only wrapped in a
 * tmux passthrough sequence (allow-passthrough on), so that the text never
 * enters a tmux buffer and its clearing reaches the terminals.
 */
bool pass_gpd_clipboard_osc52(int fd, const char *text, size_t len, bool tmux);

/*
 * A clipboard of the display, held by the process: take() owns the
 * selection with text (kept by the caller until release()), returning
 * its state or NULL when it is not available; fd() is the descriptor to
 * poll; dispatch() handles what is ready and returns false once another
 * client took the selection; release() gives it up (clearing the
 * clipboard when it is still the owner and clear is true) and frees the
 * state.
 */
typedef struct pass_gpd_clipboard_backend {
	const char *name;
	void *(*take)(const char *text, size_t len);
	int (*fd)(void *state);
	bool (*dispatch)(void *state);
	void (*release)(void *state, bool clear);
} pass_gpd_clipboard_backend;

/* Wayland: ext-data-control-v1, else wlr-data-control-unstable-v1. */
extern const pass_gpd_clipboard_backend pass_gpd_clipboard_wayland;
/* X11: the CLIPBOARD selection. */
extern const pass_gpd_clipboard_backend pass_gpd_clipboard_x11;

enum {
	PASS_GPD_CLIPBOARD_CLEARED = 0, /* given up at the timeout */
	PASS_GPD_CLIPBOARD_LOST = 1,	/* another program took it */
	PASS_GPD_CLIPBOARD_ERROR = 2,
	PASS_GPD_CLIPBOARD_NONE = 3, /* no backend could take it */
};

/*
 * Holds text with the first of the n backends that takes it, until
 * timeout_ms milliseconds (0: until it is lost). When report is not -1,
 * writes '1' on it once the selection is taken, or '0' when no backend
 * could, then closes it. Returns one of the codes above.
 */
int pass_gpd_clipboard_serve(const pass_gpd_clipboard_backend *const *backends,
			     size_t n, const char *text, size_t len,
			     unsigned long timeout_ms, int report);

/*
 * The process holding the clipboard: reads from fd "TIMEOUT\nLENGTH\n"
 * then the text, and serves it with the Wayland, then the X11 backend,
 * reporting on its standard output; the text is wiped before it returns
 * the code of pass_gpd_clipboard_serve().
 */
int pass_gpd_clipboard_daemon(int fd);

#endif /* PASS_GPD_CLIPBOARD_H */
