/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Chris <goabonga@pm.me> */

#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE /* explicit_bzero(), getifaddrs(), IFF_UP */
#endif

#include "share.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/epoll.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <unistd.h>

#define BACKLOG 8
#define TOKEN_BYTES (PASS_GPD_SHARE_TOKEN_LEN / 2)

#define PAGE_HEAD                                                              \
	"<!DOCTYPE html>\n<html lang=\"en\">\n<head>\n<meta "                  \
	"charset=\"utf-8\">\n"                                                 \
	"<meta name=\"viewport\" content=\"width=device-width, "               \
	"initial-scale=1\">\n"                                                 \
	"<meta name=\"referrer\" content=\"no-referrer\">\n"                   \
	"<title>pass-gpd</title>\n<style>\n"                                   \
	"body { margin: 0; padding: 1.5rem; font-family: sans-serif; }\n"      \
	"pre { font: 2rem/1.4 ui-monospace, monospace; white-space: "          \
	"pre-wrap; word-break: break-all; margin: 0 0 1rem; }\n"               \
	"input, button { font-size: 1.25rem; padding: 0.5rem; margin: 0 "      \
	"0.5rem 0.5rem 0; }\n"                                                 \
	"input { width: 8ch; letter-spacing: 0.2ch; }\n"                       \
	".error { color: #b00020; }\n"                                         \
	"</style>\n</head>\n<body>\n"
#define PAGE_TAIL "</body>\n</html>\n"

/* The form asking the code, then what went wrong (may be empty). */
#define FORM                                                                   \
	"<form method=\"post\">\n"                                             \
	"<p><label for=\"code\">Code shown by pass-gpd</label></p>\n"          \
	"<input id=\"code\" name=\"code\" inputmode=\"numeric\" "              \
	"pattern=\"[0-9]{6}\" maxlength=\"6\" "                                \
	"autocomplete=\"one-time-code\" required autofocus>\n"                 \
	"<button>Show</button>\n</form>\n"
static const char form_head[] = PAGE_HEAD FORM;
static const char form_error[] = PAGE_HEAD FORM "<p class=\"error\">";
static const char form_tail[] = PAGE_TAIL;
static const char blocked_head[] = PAGE_HEAD "<p class=\"error\">";

/* The secret, masked until shown, and its copy. */
static const char page_head[] =
    PAGE_HEAD "<pre id=\"mask\">&#8226;&#8226;&#8226;&#8226;&#8226;&#8226;"
	      "&#8226;&#8226;</pre>\n<pre id=\"secret\" hidden>";
static const char page_tail[] =
    "</pre>\n"
    "<button id=\"show\" type=\"button\">Show password</button>\n"
    "<button id=\"copy\" type=\"button\">Copy to clipboard</button>\n"
    "<p id=\"status\"></p>\n"
    "<script>\n"
    "(function () {\n"
    "var secret = document.getElementById('secret');\n"
    "var mask = document.getElementById('mask');\n"
    "var show = document.getElementById('show');\n"
    "var note = document.getElementById('status');\n"
    "show.onclick = function () {\n"
    "  var hidden = secret.hidden;\n"
    "  secret.hidden = !hidden;\n"
    "  mask.hidden = hidden;\n"
    "  show.textContent = hidden ? 'Hide password' : 'Show password';\n"
    "};\n"
    "function fallback(text) {\n"
    "  var area = document.createElement('textarea'), ok = false;\n"
    "  area.value = text;\n"
    "  area.setAttribute('readonly', '');\n"
    "  area.style.position = 'fixed';\n"
    "  area.style.opacity = '0';\n"
    "  document.body.appendChild(area);\n"
    "  area.select();\n"
    "  area.setSelectionRange(0, text.length);\n"
    "  try { ok = document.execCommand('copy'); } catch (e) { ok = false; "
    "}\n"
    "  document.body.removeChild(area);\n"
    "  return ok;\n"
    "}\n"
    "function done(ok) {\n"
    "  note.textContent = ok ? 'Copied' : 'Cannot copy: show it and "
    "select it';\n"
    "}\n"
    "document.getElementById('copy').onclick = function () {\n"
    "  var text = secret.textContent;\n"
    "  if (navigator.clipboard && window.isSecureContext)\n"
    "    navigator.clipboard.writeText(text).then(function () { done(true); "
    "},\n"
    "      function () { done(fallback(text)); });\n"
    "  else\n"
    "    done(fallback(text));\n"
    "};\n"
    "})();\n"
    "</script>\n" PAGE_TAIL;

static void set_error(char *error, size_t cap, const char *what)
{
	snprintf(error, cap, "%s: %s", what, strerror(errno));
}

/* The first IPv4 address of an interface that is up and not a loopback. */
static bool lan_address(struct in_addr *out)
{
	struct ifaddrs *list, *i;
	bool found = false;

	if (getifaddrs(&list) != 0)
		return false;
	for (i = list; i && !found; i = i->ifa_next) {
		if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET ||
		    !(i->ifa_flags & IFF_UP) || (i->ifa_flags & IFF_LOOPBACK))
			continue;
		memcpy(out,
		       &((struct sockaddr_in *)(void *)i->ifa_addr)->sin_addr,
		       sizeof(*out));
		found = true;
	}
	freeifaddrs(list);
	return found;
}

static bool nonblocking(int fd)
{
	int flags = fcntl(fd, F_GETFL);

	return flags >= 0 &&
	       fcntl(fd, F_SETFL, (int)((unsigned)flags | O_NONBLOCK)) == 0 &&
	       fcntl(fd, F_SETFD, FD_CLOEXEC) == 0;
}

static bool make_token(char *token)
{
	static const char hex[] = "0123456789abcdef";
	unsigned char raw[TOKEN_BYTES];
	size_t got = 0;

	while (got < sizeof(raw)) {
		ssize_t n = getrandom(raw + got, sizeof(raw) - got, 0);

		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			return false;
		got += (size_t)n;
	}
	for (size_t i = 0; i < sizeof(raw); i++) {
		token[2 * i] = hex[raw[i] >> 4U];
		token[2 * i + 1] = hex[raw[i] & 15U];
	}
	token[PASS_GPD_SHARE_TOKEN_LEN] = '\0';
	explicit_bzero(raw, sizeof(raw));
	return true;
}

/* PASS_GPD_SHARE_CODE_LEN uniform random digits. */
static bool make_code(char *code)
{
	size_t got = 0;

	while (got < PASS_GPD_SHARE_CODE_LEN) {
		unsigned char raw[16];
		ssize_t n = getrandom(raw, sizeof(raw), 0);

		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			return false;
		/* 250 is a multiple of 10: the bytes above are dropped. */
		for (ssize_t i = 0; i < n && got < PASS_GPD_SHARE_CODE_LEN; i++)
			if (raw[i] < 250)
				code[got++] = (char)('0' + raw[i] % 10);
		explicit_bzero(raw, sizeof(raw));
	}
	code[PASS_GPD_SHARE_CODE_LEN] = '\0';
	return true;
}

static void init(pass_gpd_share *s)
{
	memset(s, 0, sizeof(*s));
	s->poll_fd = s->listen_fd = -1;
	s->state = PASS_GPD_SHARE_FAILED;
	for (size_t i = 0; i < PASS_GPD_SHARE_CONNECTIONS; i++)
		s->conns[i].fd = -1;
}

bool pass_gpd_share_start(pass_gpd_share *s, const char *address,
			  unsigned short port, unsigned ttl_seconds,
			  pass_gpd_share_content content, void *data,
			  char *error, size_t cap)
{
	struct sockaddr_in sa = {0};
	socklen_t len = sizeof(sa);
	struct epoll_event ev = {0};
	char host[INET_ADDRSTRLEN];
	int one = 1;

	init(s);
	sa.sin_family = AF_INET;
	sa.sin_port = htons(port);
	if (address) {
		if (inet_pton(AF_INET, address, &sa.sin_addr) != 1) {
			snprintf(error, cap, "invalid IPv4 address: %s",
				 address);
			return false;
		}
	} else if (!lan_address(&sa.sin_addr)) {
		sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	}
	s->listen_fd = socket(AF_INET, SOCK_STREAM, 0);
	if (s->listen_fd < 0 || !nonblocking(s->listen_fd)) {
		set_error(error, cap, "socket");
		goto fail;
	}
	setsockopt(s->listen_fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	if (bind(s->listen_fd, (struct sockaddr *)&sa, sizeof(sa)) != 0 ||
	    listen(s->listen_fd, BACKLOG) != 0 ||
	    getsockname(s->listen_fd, (struct sockaddr *)&sa, &len) != 0) {
		set_error(error, cap, "cannot listen");
		goto fail;
	}
	s->poll_fd = epoll_create1(EPOLL_CLOEXEC);
	ev.events = EPOLLIN;
	ev.data.fd = s->listen_fd;
	if (s->poll_fd < 0 ||
	    epoll_ctl(s->poll_fd, EPOLL_CTL_ADD, s->listen_fd, &ev) != 0) {
		set_error(error, cap, "epoll");
		goto fail;
	}
	if (!make_token(s->token) || !make_code(s->code)) {
		set_error(error, cap, "getrandom");
		goto fail;
	}
	inet_ntop(AF_INET, &sa.sin_addr, host, sizeof(host));
	snprintf(s->url, sizeof(s->url), "http://%s:%u/%s", host,
		 (unsigned)ntohs(sa.sin_port), s->token);
	s->content = content;
	s->data = data;
	s->deadline = time(NULL) + (time_t)ttl_seconds;
	s->state = PASS_GPD_SHARE_RUNNING;
	return true;
fail:
	pass_gpd_share_stop(s);
	return false;
}

int pass_gpd_share_fd(const pass_gpd_share *s)
{
	return s->poll_fd;
}

static void close_conn(pass_gpd_share *s, pass_gpd_share_conn *c)
{
	if (c->fd < 0)
		return;
	epoll_ctl(s->poll_fd, EPOLL_CTL_DEL, c->fd, NULL);
	close(c->fd);
	c->fd = -1;
	explicit_bzero(c->request, c->len);
	c->len = 0;
	if (c->out) {
		explicit_bzero(c->out, c->size);
		free(c->out);
	}
	c->out = NULL;
	c->size = c->sent = 0;
	c->phase = PASS_GPD_SHARE_READ;
}

/* Stops accepting; the connections other than keep are dropped. */
static void finish(pass_gpd_share *s, pass_gpd_share_state state,
		   const pass_gpd_share_conn *keep)
{
	if (s->listen_fd >= 0) {
		epoll_ctl(s->poll_fd, EPOLL_CTL_DEL, s->listen_fd, NULL);
		close(s->listen_fd);
		s->listen_fd = -1;
	}
	for (size_t i = 0; i < PASS_GPD_SHARE_CONNECTIONS; i++)
		if (&s->conns[i] != keep)
			close_conn(s, &s->conns[i]);
	s->state = state;
}

static bool watch(pass_gpd_share *s, pass_gpd_share_conn *c, int op,
		  unsigned events)
{
	struct epoll_event ev = {0};

	ev.events = events;
	ev.data.fd = c->fd;
	return epoll_ctl(s->poll_fd, op, c->fd, &ev) == 0;
}

static void accept_all(pass_gpd_share *s, time_t now)
{
	while (s->listen_fd >= 0) {
		pass_gpd_share_conn *c = NULL;
		int fd = accept(s->listen_fd, NULL, NULL);

		if (fd < 0) {
			if (errno == EINTR || errno == ECONNABORTED)
				continue;
			return; /* EAGAIN, or out of descriptors for now */
		}
		for (size_t i = 0; i < PASS_GPD_SHARE_CONNECTIONS && !c; i++)
			if (s->conns[i].fd < 0)
				c = &s->conns[i];
		if (!c || !nonblocking(fd)) {
			close(fd);
			continue;
		}
		c->fd = fd;
		c->since = now;
		c->len = 0;
		c->phase = PASS_GPD_SHARE_READ;
		if (!watch(s, c, EPOLL_CTL_ADD, EPOLLIN))
			close_conn(s, c);
	}
}

/* Writes what the socket takes; once all is written, the sending side is
 * shut and the rest of the request is read and dropped until EOF, so that
 * closing does not reset the connection under the response. */
static void flush_conn(pass_gpd_share *s, pass_gpd_share_conn *c)
{
	while (c->sent < c->size) {
		ssize_t n = send(c->fd, c->out + c->sent, c->size - c->sent,
				 MSG_NOSIGNAL);

		if (n < 0 && errno == EINTR)
			continue;
		if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
			return;
		if (n <= 0) {
			close_conn(s, c);
			return;
		}
		c->sent += (size_t)n;
	}
	explicit_bzero(c->out, c->size);
	free(c->out);
	c->out = NULL;
	c->phase = PASS_GPD_SHARE_DRAIN;
	shutdown(c->fd, SHUT_WR);
	if (!watch(s, c, EPOLL_CTL_MOD, EPOLLIN))
		close_conn(s, c);
}

static void respond(pass_gpd_share *s, pass_gpd_share_conn *c, int code,
		    const char *reason, const char *type, const char *body,
		    size_t body_len)
{
	static const char format[] =
	    "HTTP/1.1 %d %s\r\n"
	    "Content-Type: %s\r\n"
	    "Content-Length: %zu\r\n"
	    "Cache-Control: no-store\r\n"
	    "Referrer-Policy: no-referrer\r\n"
	    "X-Content-Type-Options: nosniff\r\n"
	    "Content-Security-Policy: default-src 'none'; "
	    "script-src 'unsafe-inline'; style-src 'unsafe-inline'; "
	    "form-action 'self'; base-uri 'none'; frame-ancestors 'none'\r\n"
	    "Connection: close\r\n\r\n";
	int head = snprintf(NULL, 0, format, code, reason, type, body_len);

	if (head < 0)
		goto fail;
	c->size = (size_t)head + body_len;
	c->out = malloc(c->size + 1);
	if (!c->out)
		goto fail;
	snprintf(c->out, (size_t)head + 1, format, code, reason, type,
		 body_len);
	memcpy(c->out + head, body, body_len);
	c->sent = 0;
	c->phase = PASS_GPD_SHARE_WRITE;
	if (!watch(s, c, EPOLL_CTL_MOD, EPOLLOUT))
		goto fail;
	flush_conn(s, c);
	return;
fail:
	close_conn(s, c);
}

static void reject(pass_gpd_share *s, pass_gpd_share_conn *c, int code,
		   const char *reason)
{
	char body[64];
	int n = snprintf(body, sizeof(body), "%d %s\n", code, reason);

	respond(s, c, code, reason, "text/plain; charset=utf-8", body,
		(size_t)n);
	if (++s->bad >= PASS_GPD_SHARE_BAD_MAX)
		finish(s, PASS_GPD_SHARE_BLOCKED, c);
}

static const char *escape(char ch)
{
	switch (ch) {
	case '&':
		return "&amp;";
	case '<':
		return "&lt;";
	case '>':
		return "&gt;";
	case '"':
		return "&quot;";
	case '\'':
		return "&#39;";
	default:
		return NULL;
	}
}

/* Copies text at p, NUL-terminated, and returns its end. */
static char *append(char *p, const char *text)
{
	size_t n = strlen(text);

	memcpy(p, text, n + 1);
	return p + n;
}

/* head, text HTML-escaped and tail, malloc()ed, its length in *len. */
static char *page(const char *head, const char *text, const char *tail,
		  size_t *len)
{
	size_t n = strlen(head) + strlen(tail);
	char *out, *p;

	for (const char *t = text; *t; t++) {
		const char *e = escape(*t);

		n += e ? strlen(e) : 1;
	}
	out = malloc(n + 1);
	if (!out)
		return NULL;
	p = append(out, head);
	for (const char *t = text; *t; t++) {
		const char *e = escape(*t);

		if (e) {
			p = append(p, e);
		} else {
			*p++ = *t;
		}
	}
	append(p, tail);
	*len = n;
	return out;
}

/* Answers with the form, then message when it is not NULL. */
static void ask_code(pass_gpd_share *s, pass_gpd_share_conn *c, int status,
		     const char *reason, const char *message)
{
	size_t len = 0;
	char *body =
	    page(message ? form_error : form_head, message ? message : "",
		 message ? "</p>\n" PAGE_TAIL : form_tail, &len);

	if (!body) {
		close_conn(s, c);
		return;
	}
	respond(s, c, status, reason, "text/html; charset=utf-8", body, len);
	free(body);
}

static void serve(pass_gpd_share *s, pass_gpd_share_conn *c)
{
	const char *text = s->content ? s->content(s->data) : NULL;
	size_t len = 0;
	char *body = text ? page(page_head, text, page_tail, &len) : NULL;

	if (!body) {
		respond(s, c, 503, "Service Unavailable",
			"text/plain; charset=utf-8", "503\n", 4);
		finish(s, PASS_GPD_SHARE_FAILED, c);
		return;
	}
	finish(s, PASS_GPD_SHARE_SERVED, c);
	respond(s, c, 200, "OK", "text/html; charset=utf-8", body, len);
	explicit_bzero(body, len);
	free(body);
}

/* Whether target is "/TOKEN", in a time that does not depend on where it
 * differs. */
static bool token_matches(const pass_gpd_share *s, const char *target,
			  size_t len)
{
	volatile unsigned diff = len != PASS_GPD_SHARE_TOKEN_LEN + 1;

	for (size_t i = 0; i < PASS_GPD_SHARE_TOKEN_LEN + 1; i++) {
		unsigned char want = i ? (unsigned char)s->token[i - 1] : '/';
		unsigned char got = i < len ? (unsigned char)target[i] : 0;

		diff |= (unsigned)(want ^ got);
	}
	return diff == 0;
}

/* The end of the header of the request, or 0 while it is incomplete. */
static size_t header_end(const pass_gpd_share_conn *c)
{
	for (size_t i = 0; i + 1 < c->len; i++) {
		if (c->request[i] == '\n' && c->request[i + 1] == '\n')
			return i + 2;
		if (i + 3 < c->len &&
		    memcmp(c->request + i, "\r\n\r\n", 4) == 0)
			return i + 4;
	}
	return 0;
}

/* Whether the form field code=DIGITS of body is the code, in a time that
 * does not depend on where it differs. */
static bool code_matches(const pass_gpd_share *s, const char *body, size_t len)
{
	const char *field = body, *end = body + len;

	while (field < end) {
		const char *amp = memchr(field, '&', (size_t)(end - field));
		const char *stop = amp ? amp : end;

		if (stop - field == 5 + PASS_GPD_SHARE_CODE_LEN &&
		    memcmp(field, "code=", 5) == 0) {
			volatile unsigned diff = 0;

			for (size_t i = 0; i < PASS_GPD_SHARE_CODE_LEN; i++)
				diff |= (unsigned)((unsigned char)field[5 + i] ^
						   (unsigned char)s->code[i]);
			return diff == 0;
		}
		field = stop + 1;
	}
	return false;
}

/* A wrong code: the form again, or the end of the share after the last
 * attempt. */
static void wrong_code(pass_gpd_share *s, pass_gpd_share_conn *c)
{
	char message[64];
	size_t len = 0;
	char *body;

	if (++s->attempts < PASS_GPD_SHARE_ATTEMPTS) {
		unsigned left = PASS_GPD_SHARE_ATTEMPTS - s->attempts;
		snprintf(message, sizeof(message),
			 "Wrong code: %u attempt%s left.", left,
			 left > 1 ? "s" : "");
		ask_code(s, c, 403, "Forbidden", message);
		return;
	}
	finish(s, PASS_GPD_SHARE_BLOCKED, c);
	body = page(blocked_head, "Wrong code: the share is blocked.",
		    "</p>\n" PAGE_TAIL, &len);
	if (body)
		respond(s, c, 403, "Forbidden", "text/html; charset=utf-8",
			body, len);
	else
		close_conn(s, c);
	free(body);
}

/* Answers the request, whose header is head bytes long and body len. */
static void handle(pass_gpd_share *s, pass_gpd_share_conn *c, size_t head,
		   size_t len)
{
	const char *r = c->request;
	const char *end = memchr(r, '\n', c->len);
	const char *target, *stop;
	bool post = c->len > 5 && memcmp(r, "POST ", 5) == 0;

	/* "GET /TOKEN HTTP/1.1", or POST with the code. */
	if (end && end - r > 5 && (post || memcmp(r, "GET ", 4) == 0)) {
		target = r + (post ? 5 : 4);
		stop = memchr(target, ' ', (size_t)(end - target));
		if (stop && token_matches(s, target, (size_t)(stop - target))) {
			if (!post)
				ask_code(s, c, 200, "OK", NULL);
			else if (code_matches(s, r + head, len))
				serve(s, c);
			else
				wrong_code(s, c);
			return;
		}
	}
	reject(s, c, 404, "Not Found");
}

/* The Content-Length of the header (head bytes), -1 when there is none or
 * it is invalid. */
static long content_length(const pass_gpd_share_conn *c, size_t head)
{
	static const char name[] = "content-length:";
	const char *r = c->request;

	for (size_t i = 0; i < head;) {
		const char *nl = memchr(r + i, '\n', head - i);
		size_t n = nl ? (size_t)(nl - (r + i)) : head - i;

		if (n > sizeof(name) - 1 &&
		    strncasecmp(r + i, name, sizeof(name) - 1) == 0) {
			long value = 0;
			size_t j = i + sizeof(name) - 1, stop = i + n;

			while (j < stop && (r[j] == ' ' || r[j] == '\t'))
				j++;
			if (j == stop || r[j] < '0' || r[j] > '9')
				return -1;
			for (; j < stop && r[j] >= '0' && r[j] <= '9'; j++) {
				value = value * 10 + (r[j] - '0');
				if (value > PASS_GPD_SHARE_REQUEST_MAX)
					return -1;
			}
			return value;
		}
		i += n + 1;
	}
	return -1;
}

static void read_conn(pass_gpd_share *s, pass_gpd_share_conn *c)
{
	char sink[512];

	for (;;) {
		bool drain = c->phase == PASS_GPD_SHARE_DRAIN;
		char *at = drain ? sink : c->request + c->len;
		size_t room =
		    drain ? sizeof(sink) : PASS_GPD_SHARE_REQUEST_MAX - c->len;
		ssize_t n = recv(c->fd, at, room, 0);

		if (n < 0 && errno == EINTR)
			continue;
		if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
			break;
		if (n <= 0) {
			close_conn(s, c);
			break;
		}
		if (drain) {
			explicit_bzero(sink, (size_t)n);
			continue;
		}
		c->len += (size_t)n;
		size_t head = header_end(c);
		if (head && memcmp(c->request, "POST ", 5) == 0) {
			long body = content_length(c, head);
			if (body < 0) {
				reject(s, c, 411, "Length Required");
				break;
			}
			if (head + (size_t)body > PASS_GPD_SHARE_REQUEST_MAX) {
				reject(s, c, 413, "Content Too Large");
				break;
			}
			if (c->len >= head + (size_t)body) {
				handle(s, c, head, (size_t)body);
				break;
			}
		} else if (head) {
			handle(s, c, head, 0);
			break;
		}
		if (c->len == PASS_GPD_SHARE_REQUEST_MAX) {
			reject(s, c, 431, "Request Header Fields Too Large");
			break;
		}
	}
}

pass_gpd_share_state pass_gpd_share_step(pass_gpd_share *s, time_t now)
{
	if (s->poll_fd < 0)
		return s->state;
	if (s->state == PASS_GPD_SHARE_RUNNING && now >= s->deadline)
		finish(s, PASS_GPD_SHARE_EXPIRED, NULL);
	if (s->state == PASS_GPD_SHARE_RUNNING)
		accept_all(s, now);
	for (size_t i = 0; i < PASS_GPD_SHARE_CONNECTIONS; i++) {
		pass_gpd_share_conn *c = &s->conns[i];

		if (c->fd >= 0 && c->phase == PASS_GPD_SHARE_WRITE)
			flush_conn(s, c);
		else if (c->fd >= 0)
			read_conn(s, c);
		if (c->fd >= 0 && now - c->since >= PASS_GPD_SHARE_TIMEOUT)
			close_conn(s, c);
	}
	return s->state;
}

void pass_gpd_share_stop(pass_gpd_share *s)
{
	if (s->poll_fd >= 0 || s->listen_fd >= 0)
		finish(s, s->state, NULL);
	else
		for (size_t i = 0; i < PASS_GPD_SHARE_CONNECTIONS; i++)
			close_conn(s, &s->conns[i]);
	if (s->poll_fd >= 0)
		close(s->poll_fd);
	s->poll_fd = -1;
	explicit_bzero(s->token, sizeof(s->token));
	explicit_bzero(s->code, sizeof(s->code));
	explicit_bzero(s->url, sizeof(s->url));
	s->content = NULL;
	s->data = NULL;
}
