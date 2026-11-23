/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Chris <goabonga@pm.me> */

#include "generate.h"

#include <errno.h>
#include <string.h>
#include <sys/random.h>

static const char alnum[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
			    "abcdefghijklmnopqrstuvwxyz"
			    "0123456789";
static const char punct[] = "!\"#$%&'()*+,-./:;<=>?@[\\]^_`{|}~";

static bool random_bytes(unsigned char *out, size_t n)
{
	size_t got = 0;

	while (got < n) {
		ssize_t r = getrandom(out + got, n - got, 0);
		if (r < 0 && errno == EINTR)
			continue;
		if (r <= 0)
			return false;
		got += (size_t)r;
	}
	return true;
}

bool pass_gpd_generate(char *out, size_t cap, size_t length, bool symbols)
{
	char set[sizeof(alnum) + sizeof(punct)];
	size_t size = sizeof(alnum) - 1, filled = 0;
	unsigned char pool[64];

	if (length < PASS_GPD_GENERATE_MIN || length > PASS_GPD_GENERATE_MAX ||
	    cap <= length)
		return false;
	memcpy(set, alnum, size);
	if (symbols) {
		memcpy(set + size, punct, sizeof(punct) - 1);
		size += sizeof(punct) - 1;
	}
	/* Rejection sampling: only bytes below the largest multiple of the
	 * set size, so that every character is equally likely. */
	unsigned limit = 256 - 256 % (unsigned)size;
	while (filled < length) {
		if (!random_bytes(pool, sizeof(pool))) {
			explicit_bzero(out, cap);
			explicit_bzero(pool, sizeof(pool));
			return false;
		}
		for (size_t i = 0; i < sizeof(pool) && filled < length; i++)
			if (pool[i] < limit)
				out[filled++] = set[pool[i] % size];
	}
	out[filled] = '\0';
	explicit_bzero(pool, sizeof(pool));
	return true;
}
