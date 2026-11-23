/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Chris <goabonga@pm.me> */

#ifndef PASS_GPD_SHARE_H
#define PASS_GPD_SHARE_H

#include <stdbool.h>
#include <stddef.h>
#include <time.h>

/*
 * A one-shot HTTP server that shows a secret once, to the phone that scanned
 * the QR code of its URL. It lives while a dialog is open and is driven from
 * the main loop: poll pass_gpd_share_fd() for reading and call
 * pass_gpd_share_step() when it is ready (and on every tick, for the
 * timeouts). Nothing blocks.
 *
 * GET /TOKEN, with the 128-bit random token of the URL, gets a form asking
 * the one-time code of six random digits that the interface shows next to
 * the QR code; POST /TOKEN with the right code gets the page of the secret,
 * and the first one served ends the share. A wrong code gets the form
 * again, and PASS_GPD_SHARE_ATTEMPTS of them block the share. Any other
 * request gets a 404 without the content, and too many of them end it too.
 */

#define PASS_GPD_SHARE_REQUEST_MAX 8192 /* bytes of a request */
#define PASS_GPD_SHARE_TIMEOUT 5	/* seconds a connection may last */
#define PASS_GPD_SHARE_CONNECTIONS 4	/* open at once */
#define PASS_GPD_SHARE_BAD_MAX 20	/* bad requests before blocking */
#define PASS_GPD_SHARE_TOKEN_LEN 32	/* hex digits */
#define PASS_GPD_SHARE_CODE_LEN 6	/* digits of the one-time code */
#define PASS_GPD_SHARE_ATTEMPTS 3	/* wrong codes before blocking */

typedef enum pass_gpd_share_state {
	PASS_GPD_SHARE_RUNNING, /* waiting for the phone */
	PASS_GPD_SHARE_SERVED,	/* the content was sent */
	PASS_GPD_SHARE_EXPIRED, /* the time to live elapsed */
	PASS_GPD_SHARE_BLOCKED, /* too many wrong codes or bad requests */
	PASS_GPD_SHARE_FAILED	/* a socket error or no content */
} pass_gpd_share_state;

/* The text to show, asked once the right code is given (an OTP code must
 * be computed then); NULL fails the share. */
typedef const char *(*pass_gpd_share_content)(void *data);

typedef enum pass_gpd_share_phase {
	PASS_GPD_SHARE_READ,  /* reading the request */
	PASS_GPD_SHARE_WRITE, /* writing the response */
	PASS_GPD_SHARE_DRAIN  /* answered: reading what is left until EOF */
} pass_gpd_share_phase;

typedef struct pass_gpd_share_conn {
	int fd; /* -1: free */
	pass_gpd_share_phase phase;
	time_t since;
	size_t len;  /* bytes of the request read */
	char *out;   /* the response being written */
	size_t size; /* its length */
	size_t sent; /* bytes of it written */
	char request[PASS_GPD_SHARE_REQUEST_MAX];
} pass_gpd_share_conn;

typedef struct pass_gpd_share {
	int poll_fd;   /* epoll instance of the sockets, -1 when stopped */
	int listen_fd; /* -1 once it no longer accepts */
	pass_gpd_share_state state;
	time_t deadline;
	unsigned bad;
	unsigned attempts; /* wrong codes */
	pass_gpd_share_content content;
	void *data;
	char token[PASS_GPD_SHARE_TOKEN_LEN + 1];
	char code[PASS_GPD_SHARE_CODE_LEN + 1]; /* asked by the page */
	char url[64];				/* http://ADDRESS:PORT/TOKEN */
	pass_gpd_share_conn conns[PASS_GPD_SHARE_CONNECTIONS];
} pass_gpd_share;

/*
 * Listens on address (an IPv4 address; NULL for the first interface that is
 * up and not a loopback, else 127.0.0.1) and port (0: one chosen by the
 * system) for ttl_seconds, and builds s->url and s->code. False with a
 * message in error when the server cannot start; *s is then stopped.
 */
bool pass_gpd_share_start(pass_gpd_share *s, const char *address,
			  unsigned short port, unsigned ttl_seconds,
			  pass_gpd_share_content content, void *data,
			  char *error, size_t cap);

/* A descriptor that becomes readable when the share has work to do, or -1
 * once it is stopped. */
int pass_gpd_share_fd(const pass_gpd_share *s);

/*
 * Accepts, reads and answers what is ready without blocking, drops the
 * connections older than PASS_GPD_SHARE_TIMEOUT and ends the share when its
 * time to live is over at now. Returns the state; once it is no longer
 * RUNNING nothing new is accepted (a page being sent is finished).
 */
pass_gpd_share_state pass_gpd_share_step(pass_gpd_share *s, time_t now);

/* Closes everything and wipes the token, the code, the URL and the
 * buffers. */
void pass_gpd_share_stop(pass_gpd_share *s);

#endif /* PASS_GPD_SHARE_H */
