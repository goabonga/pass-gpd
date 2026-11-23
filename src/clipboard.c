/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Chris <goabonga@pm.me> */

#include "clipboard.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

enum {
	REPORT_MS = 3000, /* the clipboard process may take to answer */
	LINE_MAX_ = 32,
};

static bool set(const char *name)
{
	const char *value = getenv(name);

	return value && value[0];
}

bool pass_gpd_clipboard_in_tmux(void)
{
	return set("TMUX");
}

static bool write_all(int fd, const char *data, size_t len)
{
	size_t sent = 0;

	while (sent < len) {
		ssize_t n = write(fd, data + sent, len - sent);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			return false;
		sent += (size_t)n;
	}
	return true;
}

/* Appends the base64 of text to out (which has the room), returns the
 * end. */
static char *base64(char *out, const char *text, size_t len)
{
	static const char alphabet[] =
	    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

	for (size_t i = 0; i < len; i += 3) {
		uint32_t v = (uint32_t)(unsigned char)text[i] << 16U;
		if (i + 1 < len)
			v |= (uint32_t)(unsigned char)text[i + 1] << 8U;
		if (i + 2 < len)
			v |= (uint32_t)(unsigned char)text[i + 2];
		*out++ = alphabet[(v >> 18U) & 63U];
		*out++ = alphabet[(v >> 12U) & 63U];
		*out++ = i + 1 < len ? alphabet[(v >> 6U) & 63U] : '=';
		*out++ = i + 2 < len ? alphabet[v & 63U] : '=';
	}
	return out;
}

bool pass_gpd_clipboard_osc52(int fd, const char *text, size_t len, bool tmux)
{
	static const char plain[] = "\033]52;c;",
			  wrapped[] = "\033Ptmux;\033\033]52;c;";
	if (len > PASS_GPD_CLIPBOARD_MAX)
		return false;
	size_t encoded = (len + 2) / 3 * 4;
	size_t size = sizeof(plain) + sizeof(wrapped) + 2 * encoded + 8;
	char *seq = malloc(size), *p = seq;
	if (!seq)
		return false;
	if (tmux) {
		/* Only through the passthrough: tmux would keep the plain
		 * sequence in a buffer, and ignores an empty one, so the
		 * clearing would never reach the terminals. The escapes of
		 * the sequence are doubled in a passthrough. */
		memcpy(p, wrapped, sizeof(wrapped) - 1);
		p = base64(p + sizeof(wrapped) - 1, text, len);
		memcpy(p, "\a\033\\", 3);
		p += 3;
	} else {
		memcpy(p, plain, sizeof(plain) - 1);
		p = base64(p + sizeof(plain) - 1, text, len);
		*p++ = '\a';
	}
	bool ok = write_all(fd, seq, (size_t)(p - seq));
	explicit_bzero(seq, size);
	free(seq);
	return ok;
}

static long long milliseconds(void)
{
	struct timespec now;

	clock_gettime(CLOCK_MONOTONIC, &now);
	return (long long)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

static void report_once(int *report, char c)
{
	if (*report < 0)
		return;
	(void)!write(*report, &c, 1);
	close(*report);
	*report = -1;
}

int pass_gpd_clipboard_serve(const pass_gpd_clipboard_backend *const *backends,
			     size_t n, const char *text, size_t len,
			     unsigned long timeout_ms, int report)
{
	const pass_gpd_clipboard_backend *b = NULL;
	void *state = NULL;

	for (size_t i = 0; i < n && !state; i++) {
		b = backends[i];
		state = b->take(text, len);
	}
	if (!state) {
		report_once(&report, '0');
		return PASS_GPD_CLIPBOARD_NONE;
	}
	report_once(&report, '1');
	long long deadline = milliseconds() + (long long)timeout_ms;
	for (;;) {
		int wait = -1;
		if (timeout_ms) {
			long long left = deadline - milliseconds();
			if (left <= 0)
				break;
			wait = left > 60000 ? 60000 : (int)left;
		}
		struct pollfd p = {b->fd(state), POLLIN, 0};
		int ready = poll(&p, 1, wait);
		if (ready < 0 && errno != EINTR) {
			b->release(state, true);
			return PASS_GPD_CLIPBOARD_ERROR;
		}
		if (ready > 0 && !b->dispatch(state)) {
			b->release(state, false);
			return PASS_GPD_CLIPBOARD_LOST;
		}
	}
	b->release(state, true);
	return PASS_GPD_CLIPBOARD_CLEARED;
}

/* Reads a line of fd (without its newline) into out. */
static bool read_line(int fd, char *out, size_t cap)
{
	size_t n = 0;

	for (;;) {
		char c;
		ssize_t got = read(fd, &c, 1);
		if (got < 0 && errno == EINTR)
			continue;
		if (got <= 0)
			return false;
		if (c == '\n')
			break;
		if (n + 1 >= cap)
			return false;
		out[n++] = c;
	}
	out[n] = '\0';
	return true;
}

static bool read_number(int fd, unsigned long max, unsigned long *out)
{
	char line[LINE_MAX_], *end;

	if (!read_line(fd, line, sizeof(line)) || !line[0])
		return false;
	errno = 0;
	*out = strtoul(line, &end, 10);
	return !*end && !errno && *out <= max;
}

static bool read_all(int fd, char *out, size_t len)
{
	size_t got = 0;

	while (got < len) {
		ssize_t n = read(fd, out + got, len - got);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			return false;
		got += (size_t)n;
	}
	return true;
}

int pass_gpd_clipboard_daemon(int fd)
{
	static const pass_gpd_clipboard_backend *const backends[] = {
	    &pass_gpd_clipboard_wayland, &pass_gpd_clipboard_x11};
	unsigned long timeout, len;
	int report = fcntl(STDOUT_FILENO, F_GETFD) >= 0 ? STDOUT_FILENO : -1;

	signal(SIGPIPE, SIG_IGN); /* a reader closing its end */
	if (!read_number(fd, 86400, &timeout) ||
	    !read_number(fd, PASS_GPD_CLIPBOARD_MAX, &len)) {
		report_once(&report, '0');
		return PASS_GPD_CLIPBOARD_ERROR;
	}
	char *text = malloc(len + 1);
	if (!text) {
		report_once(&report, '0');
		return PASS_GPD_CLIPBOARD_ERROR;
	}
	bool locked = mlock(text, len + 1) == 0;
	int status = PASS_GPD_CLIPBOARD_ERROR;
	if (read_all(fd, text, len)) {
		text[len] = '\0';
		status = pass_gpd_clipboard_serve(
		    backends, sizeof(backends) / sizeof(backends[0]), text, len,
		    timeout * 1000UL, report);
		report = -1;
	}
	report_once(&report, '0');
	explicit_bzero(text, len + 1);
	if (locked)
		munlock(text, len + 1);
	free(text);
	return status;
}

/* Waits for the answer of the clipboard process: whether it took it. */
static bool took(int fd)
{
	struct pollfd p = {fd, POLLIN, 0};
	char c = '0';

	while (poll(&p, 1, REPORT_MS) < 0 && errno == EINTR)
		;
	if ((unsigned)p.revents & ((unsigned)POLLIN | (unsigned)POLLHUP))
		while (read(fd, &c, 1) < 0 && errno == EINTR)
			;
	return c == '1';
}

/* Starts the process holding the clipboard, detached from this one: self
 * re-executed, so that it holds none of the secrets of this process but
 * the copied text, given on a pipe. */
static bool start_daemon(const char *self, unsigned timeout, const char *text,
			 size_t len)
{
	char head[2 * LINE_MAX_];
	int in[2], out[2], status = 0;
	int n = snprintf(head, sizeof(head), "%u\n%zu\n", timeout, len);

	if (n < 0 || (size_t)n >= sizeof(head) || pipe(in) != 0)
		return false;
	if (pipe(out) != 0) {
		close(in[0]);
		close(in[1]);
		return false;
	}
	pid_t pid = fork();
	if (pid == 0) {
		/* The intermediate child: its child is adopted by init. */
		if (fork() != 0)
			_exit(0);
		setsid();
		if (dup2(in[0], 0) < 0 || dup2(out[1], 1) < 0)
			_exit(2);
		int null = open("/dev/null", O_RDWR);
		if (null >= 0)
			dup2(null, 2);
		for (int fd = 3; fd < 1024; fd++)
			close(fd);
		char *const argv[] = {"pass-gpd", "--clear-clipboard", NULL};
		execv(self, argv);
		_exit(2);
	}
	close(in[0]);
	close(out[1]);
	bool ok = pid > 0;
	if (ok) {
		void (*old)(int) = signal(SIGPIPE, SIG_IGN);
		ok = write_all(in[1], head, (size_t)n) &&
		     write_all(in[1], text, len);
		signal(SIGPIPE, old);
	}
	close(in[1]);
	if (pid > 0)
		while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
			;
	ok = ok && took(out[0]);
	close(out[0]);
	return ok;
}

unsigned pass_gpd_clipboard_copy(const char *text, size_t len, unsigned timeout,
				 int tty, const char *self)
{
	unsigned done = 0;

	if (len > PASS_GPD_CLIPBOARD_MAX)
		return 0;
	if (tty >= 0 && isatty(tty) &&
	    pass_gpd_clipboard_osc52(tty, text, len,
				     pass_gpd_clipboard_in_tmux()))
		done |= PASS_GPD_CLIPBOARD_TERMINAL;
	if (self && (set("WAYLAND_DISPLAY") || set("DISPLAY")) &&
	    start_daemon(self, timeout, text, len))
		done |= PASS_GPD_CLIPBOARD_NATIVE;
	return done;
}
