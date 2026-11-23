/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Chris <goabonga@pm.me> */

/*
 * Unit tests of the clipboard: the OSC 52 sequences on pipes and
 * pseudo-terminals, the holding of a selection through a fake backend,
 * and the process holding it, whose displays never exist. The variables
 * of the user's display, terminal and tmux are removed first: never the
 * user's clipboard. `test_clipboard --clear-clipboard` runs that process.
 */

#include "clipboard.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pty.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static int failures;

#define CHECK(cond)                                                            \
	do {                                                                   \
		if (!(cond)) {                                                 \
			fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, \
				__LINE__, #cond);                              \
			failures++;                                            \
		}                                                              \
	} while (0)

static char root[] = "/tmp/pass-gpd-clipboard-XXXXXX";

/* Reads what fd has within a short while, NUL-terminated, into out. */
static size_t drain(int fd, char *out, size_t cap)
{
	size_t got = 0;
	struct pollfd p = {fd, POLLIN, 0};

	while (got + 1 < cap && poll(&p, 1, 200) > 0) {
		ssize_t n = read(fd, out + got, cap - 1 - got);
		if (n <= 0)
			break;
		got += (size_t)n;
	}
	out[got] = '\0';
	return got;
}

static void test_osc52(void)
{
	int p[2];
	char out[256];

	CHECK(pipe(p) == 0);
	CHECK(pass_gpd_clipboard_osc52(p[1], "hello", 5, false));
	drain(p[0], out, sizeof(out));
	CHECK(strcmp(out, "\033]52;c;aGVsbG8=\a") == 0);

	/* In tmux, only wrapped in a passthrough, its escape doubled: the
	 * plain form would leave the text in a tmux buffer. */
	CHECK(pass_gpd_clipboard_osc52(p[1], "hi!", 3, true));
	drain(p[0], out, sizeof(out));
	CHECK(strcmp(out, "\033Ptmux;\033\033]52;c;aGkh\a\033\\") == 0);

	/* An empty text clears the clipboard. */
	CHECK(pass_gpd_clipboard_osc52(p[1], "", 0, false));
	drain(p[0], out, sizeof(out));
	CHECK(strcmp(out, "\033]52;c;\a") == 0);
	CHECK(pass_gpd_clipboard_osc52(p[1], "", 0, true));
	drain(p[0], out, sizeof(out));
	CHECK(strcmp(out, "\033Ptmux;\033\033]52;c;\a\033\\") == 0);
	CHECK(!pass_gpd_clipboard_osc52(p[1], "x", PASS_GPD_CLIPBOARD_MAX + 1,
					false));
	close(p[0]);
	close(p[1]);
}

static void test_copy_to_the_terminal(void)
{
	int master, slave, p[2];
	char out[256];
	struct termios raw;

	CHECK(openpty(&master, &slave, NULL, NULL, NULL) == 0);
	cfmakeraw(&raw);
	tcsetattr(slave, TCSANOW, &raw);
	CHECK(pass_gpd_clipboard_copy("secret", 6, 45, slave, NULL) ==
	      PASS_GPD_CLIPBOARD_TERMINAL);
	drain(master, out, sizeof(out));
	CHECK(strcmp(out, "\033]52;c;c2VjcmV0\a") == 0);

	setenv("TMUX", "/nonexistent/tmux,1,0", 1);
	CHECK(pass_gpd_clipboard_in_tmux());
	CHECK(pass_gpd_clipboard_copy("secret", 6, 45, slave, NULL) ==
	      PASS_GPD_CLIPBOARD_TERMINAL);
	drain(master, out, sizeof(out));
	CHECK(strcmp(out, "\033Ptmux;\033\033]52;c;c2VjcmV0\a\033\\") == 0);
	unsetenv("TMUX");
	CHECK(!pass_gpd_clipboard_in_tmux());

	/* Not a terminal, no display: nothing is done, nothing claimed. */
	CHECK(pipe(p) == 0);
	CHECK(pass_gpd_clipboard_copy("secret", 6, 45, p[1], NULL) == 0);
	CHECK(drain(p[0], out, sizeof(out)) == 0);
	CHECK(pass_gpd_clipboard_copy("secret", 6, 45, -1, NULL) == 0);
	CHECK(pass_gpd_clipboard_copy("x", PASS_GPD_CLIPBOARD_MAX + 1, 45,
				      slave, NULL) == 0);
	close(p[0]);
	close(p[1]);
	close(master);
	close(slave);
}

/* A backend whose selection is a pipe: a byte 'p' is a paste, any other
 * one another client taking the selection. */
typedef struct fake {
	int fds[2];
	bool available;
	int takes, pastes, releases;
	bool cleared;
	char text[32];
} fake;

static fake the_fake;

static void *fake_take(const char *text, size_t len)
{
	fake *f = &the_fake;

	f->takes++;
	if (!f->available)
		return NULL;
	snprintf(f->text, sizeof(f->text), "%.*s", (int)len, text);
	return f;
}

static int fake_fd(void *state)
{
	return ((fake *)state)->fds[0];
}

static bool fake_dispatch(void *state)
{
	fake *f = state;
	char c = 0;

	if (read(f->fds[0], &c, 1) != 1)
		return false;
	if (c == 'p')
		f->pastes++;
	return c == 'p';
}

static void fake_release(void *state, bool clear)
{
	fake *f = state;

	f->releases++;
	f->cleared = clear;
}

static const pass_gpd_clipboard_backend fake_backend = {
    "fake", fake_take, fake_fd, fake_dispatch, fake_release};

/* The report of the clipboard process: '1', '0', or 0 when none. */
static char report(int fd)
{
	char c = 0;

	if (read(fd, &c, 1) != 1)
		c = 0;
	return c;
}

static long long milliseconds(void)
{
	struct timespec now;

	clock_gettime(CLOCK_MONOTONIC, &now);
	return (long long)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

static void test_serve(void)
{
	const pass_gpd_clipboard_backend *const backends[] = {&fake_backend};
	int r[2];
	fake *f = &the_fake;

	CHECK(pipe(f->fds) == 0);

	/* No backend takes it: told at once. */
	CHECK(pipe(r) == 0);
	CHECK(pass_gpd_clipboard_serve(backends, 1, "pw", 2, 100, r[1]) ==
	      PASS_GPD_CLIPBOARD_NONE);
	CHECK(report(r[0]) == '0');
	CHECK(f->takes == 1 && f->releases == 0);
	close(r[0]);

	/* Held until the timeout, served meanwhile, then given up. */
	f->available = true;
	CHECK(write(f->fds[1], "pp", 2) == 2);
	CHECK(pipe(r) == 0);
	long long start = milliseconds();
	CHECK(pass_gpd_clipboard_serve(backends, 1, "pw", 2, 300, r[1]) ==
	      PASS_GPD_CLIPBOARD_CLEARED);
	CHECK(milliseconds() - start >= 290);
	CHECK(report(r[0]) == '1');
	CHECK(strcmp(f->text, "pw") == 0);
	CHECK(f->pastes == 2 && f->releases == 1 && f->cleared);
	close(r[0]);

	/* Another client takes the selection: left alone, at once. */
	CHECK(write(f->fds[1], "px", 2) == 2);
	start = milliseconds();
	CHECK(pass_gpd_clipboard_serve(backends, 1, "pw", 2, 10000, -1) ==
	      PASS_GPD_CLIPBOARD_LOST);
	CHECK(milliseconds() - start < 5000);
	CHECK(f->pastes == 3 && f->releases == 2 && !f->cleared);

	/* Without a timeout, held until it is lost. */
	CHECK(write(f->fds[1], "x", 1) == 1);
	CHECK(pass_gpd_clipboard_serve(backends, 1, "pw", 2, 0, -1) ==
	      PASS_GPD_CLIPBOARD_LOST);
	close(f->fds[0]);
	close(f->fds[1]);
}

/* Runs the clipboard process on message; its exit status, its report in
 * *said. */
static int daemon_on(const char *message, size_t len, char *said)
{
	int in[2], out[2], status = 0;

	*said = 0;
	if (pipe(in) != 0 || pipe(out) != 0)
		return -1;
	pid_t pid = fork();
	if (pid == 0) {
		close(in[1]);
		close(out[0]);
		dup2(out[1], STDOUT_FILENO);
		close(out[1]);
		_exit(pass_gpd_clipboard_daemon(in[0]));
	}
	close(in[0]);
	close(out[1]);
	CHECK(write(in[1], message, len) == (ssize_t)len);
	close(in[1]);
	*said = report(out[0]);
	close(out[0]);
	while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
		;
	return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

static void test_daemon(void)
{
	char said;

	/* No display: nothing holds it. */
	CHECK(daemon_on("45\n6\nsecret", 12, &said) == PASS_GPD_CLIPBOARD_NONE);
	CHECK(said == '0');
	/* Bad messages. */
	CHECK(daemon_on("45\n", 3, &said) == PASS_GPD_CLIPBOARD_ERROR);
	CHECK(said == '0');
	CHECK(daemon_on("x\n6\nsecret", 10, &said) == PASS_GPD_CLIPBOARD_ERROR);
	CHECK(daemon_on("45\n99999999\nx", 13, &said) ==
	      PASS_GPD_CLIPBOARD_ERROR);
	CHECK(daemon_on("45\n6\nsec", 8, &said) == PASS_GPD_CLIPBOARD_ERROR);
	CHECK(said == '0');
}

static void test_copy_to_a_missing_display(void)
{
	char display[96];

	/* A Wayland display that does not exist: the clipboard process
	 * starts, finds no clipboard and says so; nothing is claimed. */
	snprintf(display, sizeof(display), "%s/no-wayland", root);
	setenv("WAYLAND_DISPLAY", display, 1);
	CHECK(pass_gpd_clipboard_copy("secret", 6, 1, -1, "/proc/self/exe") ==
	      0);
	/* A process that cannot start says nothing: nothing is claimed. */
	CHECK(pass_gpd_clipboard_copy("secret", 6, 1, -1, "/nonexistent") == 0);
	unsetenv("WAYLAND_DISPLAY");
}

int main(int argc, char **argv)
{
	if (argc == 2 && strcmp(argv[1], "--clear-clipboard") == 0)
		return pass_gpd_clipboard_daemon(STDIN_FILENO);
	/* Never the user's display, terminal or tmux. */
	unsetenv("WAYLAND_DISPLAY");
	unsetenv("DISPLAY");
	unsetenv("TMUX");
	unsetenv("TMUX_PANE");
	if (!mkdtemp(root))
		return 1;
	setenv("XDG_RUNTIME_DIR", root, 1);
	test_osc52();
	test_copy_to_the_terminal();
	test_serve();
	test_daemon();
	test_copy_to_a_missing_display();
	rmdir(root);
	if (failures) {
		fprintf(stderr, "%d check(s) failed\n", failures);
		return 1;
	}
	puts("all tests passed");
	return 0;
}
