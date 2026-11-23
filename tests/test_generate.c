/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Chris <goabonga@pm.me> */

/* Unit tests of the password generator. */

#include "generate.h"

#include <stdio.h>
#include <string.h>

static int failures;

#define CHECK(cond)                                                            \
	do {                                                                   \
		if (!(cond)) {                                                 \
			fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, \
				__LINE__, #cond);                              \
			failures++;                                            \
		}                                                              \
	} while (0)

static bool alnum(char c)
{
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
	       (c >= '0' && c <= '9');
}

static bool punct(char c)
{
	return c > ' ' && c < 127 && !alnum(c);
}

static void test_lengths(void)
{
	char out[PASS_GPD_GENERATE_MAX + 1];

	CHECK(pass_gpd_generate(out, sizeof(out), 25, true));
	CHECK(strlen(out) == 25);
	CHECK(pass_gpd_generate(out, sizeof(out), 1, false));
	CHECK(strlen(out) == 1);
	CHECK(pass_gpd_generate(out, sizeof(out), PASS_GPD_GENERATE_MAX, true));
	CHECK(strlen(out) == PASS_GPD_GENERATE_MAX);
	CHECK(!pass_gpd_generate(out, sizeof(out), 0, true));
	CHECK(!pass_gpd_generate(out, sizeof(out), PASS_GPD_GENERATE_MAX + 1,
				 true));
	CHECK(!pass_gpd_generate(out, 25, 25, true)); /* no room for NUL */
}

static void test_classes(void)
{
	char out[PASS_GPD_GENERATE_MAX + 1];
	bool symbol = false, letter = false, digit = false;
	int counts[128] = {0};

	CHECK(
	    pass_gpd_generate(out, sizeof(out), PASS_GPD_GENERATE_MAX, false));
	for (size_t i = 0; out[i]; i++)
		CHECK(alnum(out[i]));
	for (int round = 0; round < 20; round++) {
		CHECK(pass_gpd_generate(out, sizeof(out), PASS_GPD_GENERATE_MAX,
					true));
		for (size_t i = 0; out[i]; i++) {
			CHECK(alnum(out[i]) || punct(out[i]));
			symbol = symbol || punct(out[i]);
			letter = letter || (out[i] >= 'a' && out[i] <= 'z');
			digit = digit || (out[i] >= '0' && out[i] <= '9');
			counts[(unsigned char)out[i] & 127U]++;
		}
	}
	CHECK(symbol && letter && digit);
	/* 20480 draws over 94 characters: about 218 each; every character
	 * appears and none dominates. */
	for (int c = 33; c < 127; c++)
		CHECK(counts[c] > 100 && counts[c] < 400);
}

static void test_distinct(void)
{
	char a[64], b[64];

	CHECK(pass_gpd_generate(a, sizeof(a), 32, true));
	CHECK(pass_gpd_generate(b, sizeof(b), 32, true));
	CHECK(strcmp(a, b) != 0);
}

int main(void)
{
	test_lengths();
	test_classes();
	test_distinct();
	if (failures) {
		fprintf(stderr, "%d check(s) failed\n", failures);
		return 1;
	}
	puts("all tests passed");
	return 0;
}
