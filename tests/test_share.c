/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Chris <goabonga@pm.me> */

#include "share.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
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

typedef struct secret {
	int calls;
	const char *text;
} secret;

static const char *content(void *data)
{
	secret *s = data;

	s->calls++;
	return s->text;
}

static unsigned short port_of(const pass_gpd_share *s)
{
	const char *colon = strrchr(s->url, ':');

	return colon ? (unsigned short)strtoul(colon + 1, NULL, 10) : 0;
}

/* A client socket connected to the share, or -1 when refused. */
static int dial(unsigned short port)
{
	struct sockaddr_in sa = {0};
	int fd = socket(AF_INET, SOCK_STREAM, 0);

	if (fd < 0)
		return -1;
	sa.sin_family = AF_INET;
	sa.sin_port = htons(port);
	sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
		close(fd);
		return -1;
	}
	return fd;
}

/* Runs the share until the server closes the connection fd and returns what
 * it sent, malloc()ed and NUL-terminated (NULL after about two seconds). */
static char *receive(pass_gpd_share *s, int fd, time_t now)
{
	size_t len = 0, cap = 1024;
	char *out = malloc(cap);

	for (int round = 0; out && round < 200; round++) {
		struct pollfd fds[2] = {{pass_gpd_share_fd(s), POLLIN, 0},
					{fd, POLLIN, 0}};
		ssize_t n;

		poll(fds, 2, 10);
		pass_gpd_share_step(s, now);
		if (len + 512 > cap) {
			char *more = realloc(out, cap * 2);

			if (!more)
				break;
			out = more;
			cap *= 2;
		}
		n = recv(fd, out + len, cap - len - 1, MSG_DONTWAIT);
		if (n == 0 && len < cap) {
			out[len] = '\0';
			return out;
		}
		if (n > 0 && (size_t)n < cap - len)
			len += (size_t)n;
		else if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK)
			break;
	}
	free(out);
	return NULL;
}

static bool send_all(int fd, const char *data, size_t len)
{
	while (len) {
		ssize_t n = send(fd, data, len, MSG_NOSIGNAL);

		if (n <= 0)
			return false;
		data += n;
		len -= (size_t)n;
	}
	return true;
}

/* Sends a request on a new connection and returns the response. */
static char *ask(pass_gpd_share *s, const char *request, size_t len)
{
	int fd = dial(port_of(s));
	char *out = NULL;

	if (fd < 0)
		return NULL;
	if (send_all(fd, request, len))
		out = receive(s, fd, time(NULL));
	close(fd);
	return out;
}

static char *get(pass_gpd_share *s, const char *path)
{
	char request[256];
	int n = snprintf(request, sizeof(request),
			 "GET %s HTTP/1.1\r\nHost: phone\r\n\r\n", path);

	return ask(s, request, (size_t)n);
}

/* Posts body to path on a new connection and returns the response. */
static char *post(pass_gpd_share *s, const char *path, const char *body)
{
	char request[512];
	int n = snprintf(request, sizeof(request),
			 "POST %s HTTP/1.1\r\nHost: phone\r\n"
			 "Content-Type: application/x-www-form-urlencoded\r\n"
			 "Content-Length: %zu\r\n\r\n%s",
			 path, strlen(body), body);

	return ask(s, request, (size_t)n);
}

/* Posts the code to the share. */
static char *post_code(pass_gpd_share *s, const char *code)
{
	char path[64], body[64];

	snprintf(path, sizeof(path), "/%s", s->token);
	snprintf(body, sizeof(body), "code=%s", code);
	return post(s, path, body);
}

/* A code of the right form that is not the code of the share. */
static void wrong(const pass_gpd_share *s, char *out)
{
	snprintf(out, PASS_GPD_SHARE_CODE_LEN + 1, "%s", s->code);
	out[0] = out[0] == '9' ? '0' : (char)(out[0] + 1);
}

static bool start(pass_gpd_share *s, secret *data, unsigned ttl)
{
	char error[256] = "";
	bool ok = pass_gpd_share_start(s, "127.0.0.1", 0, ttl, content, data,
				       error, sizeof(error));

	if (!ok)
		fprintf(stderr, "cannot start: %s\n", error);
	return ok;
}

static void test_start(void)
{
	pass_gpd_share s;
	secret data = {0, "x"};
	char error[256] = "";
	char prefix[64];

	if (!start(&s, &data, 60))
		return;
	CHECK(pass_gpd_share_fd(&s) >= 0);
	CHECK(strlen(s.token) == PASS_GPD_SHARE_TOKEN_LEN);
	CHECK(strspn(s.token, "0123456789abcdef") == PASS_GPD_SHARE_TOKEN_LEN);
	CHECK(strlen(s.code) == PASS_GPD_SHARE_CODE_LEN);
	CHECK(strspn(s.code, "0123456789") == PASS_GPD_SHARE_CODE_LEN);
	CHECK(port_of(&s) != 0);
	snprintf(prefix, sizeof(prefix), "http://127.0.0.1:%u/",
		 (unsigned)port_of(&s));
	CHECK(strncmp(s.url, prefix, strlen(prefix)) == 0);
	CHECK(strcmp(s.url + strlen(prefix), s.token) == 0);
	CHECK(pass_gpd_share_step(&s, time(NULL)) == PASS_GPD_SHARE_RUNNING);
	{
		pass_gpd_share other;

		CHECK(start(&other, &data, 60));
		CHECK(strcmp(other.token, s.token) != 0);
		pass_gpd_share_stop(&other);
	}
	pass_gpd_share_stop(&s);
	CHECK(data.calls == 0);
	CHECK(s.code[0] == '\0');

	/* the address of the network, or the loopback */
	CHECK(pass_gpd_share_start(&s, NULL, 0, 60, content, &data, error,
				   sizeof(error)));
	CHECK(strncmp(s.url, "http://", 7) == 0);
	pass_gpd_share_stop(&s);

	CHECK(!pass_gpd_share_start(&s, "not an address", 0, 60, content, &data,
				    error, sizeof(error)));
	CHECK(strstr(error, "not an address") != NULL);
	CHECK(pass_gpd_share_fd(&s) == -1);
	pass_gpd_share_stop(&s);
}

static void test_serve_once(void)
{
	pass_gpd_share s;
	secret data = {0, "a<b>&\"c\" 'd'"};
	char path[64], *r;

	if (!start(&s, &data, 60))
		return;

	r = get(&s, "/0123456789abcdef0123456789abcdef");
	CHECK(r && strncmp(r, "HTTP/1.1 404 ", 13) == 0);
	CHECK(r && !strstr(r, "a&lt;b"));
	free(r);
	r = get(&s, "/");
	CHECK(r && strncmp(r, "HTTP/1.1 404 ", 13) == 0);
	free(r);
	/* the token with something after it, or another method */
	snprintf(path, sizeof(path), "/%sx", s.token);
	r = get(&s, path);
	CHECK(r && strncmp(r, "HTTP/1.1 404 ", 13) == 0);
	free(r);
	path[PASS_GPD_SHARE_TOKEN_LEN] = '\0';
	r = get(&s, path); /* one digit short */
	CHECK(r && strncmp(r, "HTTP/1.1 404 ", 13) == 0);
	free(r);
	{
		char request[256], code[16];
		int n = snprintf(request, sizeof(request),
				 "PUT /%s HTTP/1.1\r\n\r\n", s.token);

		r = ask(&s, request, (size_t)n);
		CHECK(r && strncmp(r, "HTTP/1.1 404 ", 13) == 0);
		free(r);
		/* a post without its length, or with the code elsewhere */
		n = snprintf(request, sizeof(request),
			     "POST /%s HTTP/1.1\r\n\r\ncode=%s", s.token,
			     s.code);
		r = ask(&s, request, (size_t)n);
		CHECK(r && strncmp(r, "HTTP/1.1 411 ", 13) == 0);
		free(r);
		snprintf(code, sizeof(code), "%s", s.code);
		snprintf(request, sizeof(request), "/x%s", s.token);
		r = post(&s, request, code);
		CHECK(r && strncmp(r, "HTTP/1.1 404 ", 13) == 0);
		free(r);
	}
	CHECK(data.calls == 0);
	CHECK(pass_gpd_share_step(&s, time(NULL)) == PASS_GPD_SHARE_RUNNING);

	/* the URL alone gives the form asking the code, not the secret */
	snprintf(path, sizeof(path), "/%s", s.token);
	r = get(&s, path);
	CHECK(r && strncmp(r, "HTTP/1.1 200 OK\r\n", 17) == 0);
	CHECK(r && strstr(r, "<form method=\"post\">"));
	CHECK(r && strstr(r, "name=\"code\""));
	CHECK(r && !strstr(r, "a&lt;b") && !strstr(r, "id=\"secret\""));
	CHECK(r && !strstr(r, s.code));
	free(r);
	CHECK(data.calls == 0);

	/* a wrong code gets the form again, without the secret */
	{
		char bad[PASS_GPD_SHARE_CODE_LEN + 1];

		wrong(&s, bad);
		r = post_code(&s, bad);
		CHECK(r && strncmp(r, "HTTP/1.1 403 ", 13) == 0);
		CHECK(r && strstr(r, "Wrong code: 2 attempts left."));
		CHECK(r && strstr(r, "name=\"code\""));
		CHECK(r && !strstr(r, "a&lt;b"));
		free(r);
	}
	CHECK(data.calls == 0);
	CHECK(pass_gpd_share_step(&s, time(NULL)) == PASS_GPD_SHARE_RUNNING);

	/* the right code, among other fields, gets the secret */
	{
		char body[64];

		snprintf(body, sizeof(body), "x=1&code=%s&y=2", s.code);
		r = post(&s, path, body);
	}
	CHECK(r && strncmp(r, "HTTP/1.1 200 OK\r\n", 17) == 0);
	CHECK(r && strstr(r, "\r\nContent-Type: text/html; charset=utf-8\r\n"));
	CHECK(r && strstr(r, "\r\nCache-Control: no-store\r\n"));
	CHECK(r && strstr(r, "\r\nReferrer-Policy: no-referrer\r\n"));
	CHECK(r && strstr(r, "\r\nX-Content-Type-Options: nosniff\r\n"));
	CHECK(r && strstr(r, "\r\nContent-Security-Policy: default-src "
			     "'none'; script-src 'unsafe-inline'; style-src "
			     "'unsafe-inline';"));
	CHECK(r && strstr(r, "\r\nConnection: close\r\n"));
	CHECK(r && strstr(r, "<pre id=\"secret\" hidden>"
			     "a&lt;b&gt;&amp;&quot;c&quot; &#39;d&#39;</pre>"));
	CHECK(r && !strstr(r, "a<b>"));
	CHECK(r && strstr(r, "name=\"viewport\""));
	/* masked, with a button to show it and one to copy it */
	CHECK(r && strstr(r, "<pre id=\"mask\">&#8226;&#8226;"));
	CHECK(r && strstr(r, ">Show password</button>"));
	CHECK(r && strstr(r, ">Copy to clipboard</button>"));
	CHECK(r && strstr(r, "navigator.clipboard.writeText"));
	CHECK(r && strstr(r, "document.execCommand('copy')"));
	/* the script keeps its names out of window (window.status is a
	 * string): it runs in a function */
	CHECK(r && strstr(r, "<script>\n(function () {\n"));
	CHECK(r && strstr(r, "})();\n</script>"));
	CHECK(r && !strstr(r, "var status"));
	CHECK(r && !strstr(r, "src=") && !strstr(r, "href="));
	if (r) {
		const char *body = strstr(r, "\r\n\r\n");
		const char *length = strstr(r, "Content-Length: ");

		CHECK(body && length &&
		      strtoul(length + 16, NULL, 10) == strlen(body + 4));
	}
	free(r);
	CHECK(data.calls == 1);
	CHECK(pass_gpd_share_step(&s, time(NULL)) == PASS_GPD_SHARE_SERVED);

	/* the second visit is refused */
	{
		int fd = dial(port_of(&s));

		CHECK(fd < 0);
		if (fd >= 0)
			close(fd);
	}
	CHECK(data.calls == 1);
	pass_gpd_share_stop(&s);
	CHECK(s.url[0] == '\0' && s.token[0] == '\0' && s.code[0] == '\0');
	{
		bool zero = true;

		for (size_t i = 0; i < sizeof(s.url); i++)
			zero = zero && s.url[i] == 0;
		for (size_t i = 0; i < sizeof(s.token); i++)
			zero = zero && s.token[i] == 0;
		CHECK(zero);
	}
	CHECK(pass_gpd_share_fd(&s) == -1);
	CHECK(pass_gpd_share_step(&s, time(NULL)) == PASS_GPD_SHARE_SERVED);
	pass_gpd_share_stop(&s); /* twice is harmless */
}

static void test_content_at_request_time(void)
{
	pass_gpd_share s;
	secret data = {0, "123456"};
	char path[64], *r;

	if (!start(&s, &data, 60))
		return;
	data.text = "654321"; /* the next OTP code */
	snprintf(path, sizeof(path), "/%s", s.token);
	/* a request in pieces, its header ended by bare newlines */
	{
		int fd = dial(port_of(&s));
		char head[160];

		snprintf(head, sizeof(head),
			 "POST %s HTTP/1.0\nContent-Length: 11\n\ncode=", path);
		CHECK(fd >= 0 && send_all(fd, head, strlen(head)));
		for (int i = 0; i < 5; i++)
			pass_gpd_share_step(&s, time(NULL));
		CHECK(data.calls == 0);
		CHECK(fd >= 0 && send_all(fd, s.code, PASS_GPD_SHARE_CODE_LEN));
		r = fd >= 0 ? receive(&s, fd, time(NULL)) : NULL;
		if (fd >= 0)
			close(fd);
	}
	CHECK(r && strncmp(r, "HTTP/1.1 200 OK\r\n", 17) == 0);
	CHECK(r && strstr(r, "hidden>654321</pre>"));
	CHECK(r && !strstr(r, "123456"));
	free(r);
	CHECK(data.calls == 1);
	pass_gpd_share_stop(&s);
}

static void test_no_content(void)
{
	pass_gpd_share s;
	secret data = {0, NULL};
	char path[64], *r;

	if (!start(&s, &data, 60))
		return;
	(void)path;
	r = post_code(&s, s.code);
	CHECK(r && strncmp(r, "HTTP/1.1 503 ", 13) == 0);
	free(r);
	CHECK(pass_gpd_share_step(&s, time(NULL)) == PASS_GPD_SHARE_FAILED);
	pass_gpd_share_stop(&s);
}

static void test_wrong_codes(void)
{
	pass_gpd_share s;
	secret data = {0, "x"};
	char bad[PASS_GPD_SHARE_CODE_LEN + 1], *r;

	if (!start(&s, &data, 60))
		return;
	wrong(&s, bad);
	r = post_code(&s, bad);
	CHECK(r && strstr(r, "Wrong code: 2 attempts left."));
	free(r);
	r = post_code(&s, "12345"); /* too short: wrong too */
	CHECK(r && strstr(r, "Wrong code: 1 attempt left."));
	free(r);
	CHECK(pass_gpd_share_step(&s, time(NULL)) == PASS_GPD_SHARE_RUNNING);
	/* the third one blocks the share */
	r = post_code(&s, bad);
	CHECK(r && strncmp(r, "HTTP/1.1 403 ", 13) == 0);
	CHECK(r && strstr(r, "the share is blocked"));
	CHECK(r && !strstr(r, "name=\"code\""));
	free(r);
	CHECK(pass_gpd_share_step(&s, time(NULL)) == PASS_GPD_SHARE_BLOCKED);
	/* even the right code is now refused */
	{
		int fd = dial(port_of(&s));

		CHECK(fd < 0);
		if (fd >= 0)
			close(fd);
	}
	CHECK(data.calls == 0);
	pass_gpd_share_stop(&s);
}

static void test_expiry(void)
{
	pass_gpd_share s;
	secret data = {0, "x"};
	time_t now = time(NULL);
	int fd;

	if (!start(&s, &data, 30))
		return;
	CHECK(pass_gpd_share_step(&s, now + 29) == PASS_GPD_SHARE_RUNNING);
	CHECK(pass_gpd_share_step(&s, now + 31) == PASS_GPD_SHARE_EXPIRED);
	fd = dial(port_of(&s));
	CHECK(fd < 0);
	if (fd >= 0)
		close(fd);
	CHECK(pass_gpd_share_step(&s, now + 32) == PASS_GPD_SHARE_EXPIRED);
	CHECK(data.calls == 0);
	pass_gpd_share_stop(&s);
}

static void test_limits(void)
{
	pass_gpd_share s;
	secret data = {0, "x"};
	char *big, *r;
	size_t size = PASS_GPD_SHARE_REQUEST_MAX + 2000;

	if (!start(&s, &data, 60))
		return;

	/* a request larger than the limit */
	big = malloc(size);
	if (big) {
		int n = snprintf(big, size, "GET /%s HTTP/1.1\r\nX: ", s.token);

		memset(big + n, 'a', size - (size_t)n);
		r = ask(&s, big, size);
		CHECK(r && strncmp(r, "HTTP/1.1 431 ", 13) == 0);
		free(r);
		free(big);
	}
	CHECK(data.calls == 0);
	CHECK(pass_gpd_share_step(&s, time(NULL)) == PASS_GPD_SHARE_RUNNING);

	/* a silent connection is dropped after the timeout */
	{
		int fd = dial(port_of(&s));

		pass_gpd_share_step(&s, time(NULL));
		r = fd >= 0
			? receive(&s, fd, time(NULL) + PASS_GPD_SHARE_TIMEOUT)
			: NULL;
		CHECK(r && r[0] == '\0');
		free(r);
		if (fd >= 0)
			close(fd);
	}
	CHECK(pass_gpd_share_step(&s, time(NULL)) == PASS_GPD_SHARE_RUNNING);

	/* more connections than the limit: the extra ones are closed */
	{
		int fds[PASS_GPD_SHARE_CONNECTIONS + 1];

		for (int i = 0; i < PASS_GPD_SHARE_CONNECTIONS + 1; i++) {
			fds[i] = dial(port_of(&s));
			pass_gpd_share_step(&s, time(NULL));
		}
		r = fds[PASS_GPD_SHARE_CONNECTIONS] >= 0
			? receive(&s, fds[PASS_GPD_SHARE_CONNECTIONS],
				  time(NULL))
			: NULL;
		CHECK(r && r[0] == '\0');
		free(r);
		for (int i = 0; i < PASS_GPD_SHARE_CONNECTIONS + 1; i++)
			if (fds[i] >= 0)
				close(fds[i]);
		pass_gpd_share_step(&s, time(NULL));
	}

	/* the share ends after too many bad requests (one was the 431) */
	for (int i = 1; i < PASS_GPD_SHARE_BAD_MAX; i++) {
		r = get(&s, "/guess");
		CHECK(r && strncmp(r, "HTTP/1.1 404 ", 13) == 0);
		free(r);
		CHECK(pass_gpd_share_step(&s, time(NULL)) ==
		      (i + 1 < PASS_GPD_SHARE_BAD_MAX
			   ? PASS_GPD_SHARE_RUNNING
			   : PASS_GPD_SHARE_BLOCKED));
	}
	{
		int fd = dial(port_of(&s));

		CHECK(fd < 0);
		if (fd >= 0)
			close(fd);
	}
	CHECK(data.calls == 0);
	pass_gpd_share_stop(&s);
}

int main(void)
{
	test_start();
	test_serve_once();
	test_content_at_request_time();
	test_no_content();
	test_wrong_codes();
	test_expiry();
	test_limits();
	if (failures) {
		fprintf(stderr, "%d check(s) failed\n", failures);
		return 1;
	}
	puts("all tests passed");
	return 0;
}
