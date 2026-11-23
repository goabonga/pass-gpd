/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Chris <goabonga@pm.me> */

#include "qr.h"

#include <stdio.h>
#include <stdlib.h>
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

#define SIDE(qr) ((qr).size + 2 * PASS_GPD_QR_QUIET)

static void test_parse(void)
{
	pass_gpd_qr_graphics g = PASS_GPD_QR_ASCII;

	CHECK(pass_gpd_qr_graphics_parse("auto", &g) && g == PASS_GPD_QR_AUTO);
	CHECK(pass_gpd_qr_graphics_parse("kitty", &g) &&
	      g == PASS_GPD_QR_KITTY);
	CHECK(pass_gpd_qr_graphics_parse("sixel", &g) &&
	      g == PASS_GPD_QR_SIXEL);
	CHECK(pass_gpd_qr_graphics_parse("ascii", &g) &&
	      g == PASS_GPD_QR_ASCII);
	CHECK(!pass_gpd_qr_graphics_parse("Kitty", &g));
	CHECK(!pass_gpd_qr_graphics_parse("none", &g));
	CHECK(!pass_gpd_qr_graphics_parse("", &g));
	CHECK(!pass_gpd_qr_graphics_parse(NULL, &g));
	CHECK(g == PASS_GPD_QR_ASCII);
}

/* The 7 x 7 finder pattern whose top left module is (x, y): a dark ring, a
 * light ring and a dark 3 x 3 centre. */
static bool finder(const pass_gpd_qr *qr, int x, int y)
{
	for (int j = 0; j < 7; j++)
		for (int i = 0; i < 7; i++) {
			int ring = i < j ? i : j;
			int far = 6 - (i > j ? i : j);
			bool dark = (ring < far ? ring : far) != 1;

			if (pass_gpd_qr_dark(qr, x + i, y + j) != dark)
				return false;
		}
	return true;
}

static void test_encode(void)
{
	pass_gpd_qr qr;
	char error[128] = "";

	CHECK(pass_gpd_qr_encode(&qr, "hello", error, sizeof(error)));
	CHECK(qr.size == 21); /* version 1 */
	CHECK(finder(&qr, 0, 0));
	CHECK(finder(&qr, qr.size - 7, 0));
	CHECK(finder(&qr, 0, qr.size - 7));
	CHECK(!finder(&qr, qr.size - 7, qr.size - 7));
	for (int i = -PASS_GPD_QR_QUIET; i < qr.size + PASS_GPD_QR_QUIET; i++) {
		CHECK(!pass_gpd_qr_dark(&qr, i, -1));
		CHECK(!pass_gpd_qr_dark(&qr, -1, i));
		CHECK(!pass_gpd_qr_dark(&qr, i, qr.size));
		CHECK(!pass_gpd_qr_dark(&qr, qr.size, i));
	}
	pass_gpd_qr_free(&qr);
	CHECK(qr.modules == NULL && qr.size == 0);
	CHECK(!pass_gpd_qr_dark(&qr, 0, 0));

	/* a 2FA URL takes a larger version: 4 * version + 17 modules */
	CHECK(pass_gpd_qr_encode(
	    &qr,
	    "otpauth://totp/Example:alice@example.com?secret="
	    "JBSWY3DPEHPK3PXPJBSWY3DPEHPK3PXP&issuer=Example",
	    error, sizeof(error)));
	CHECK(qr.size > 21 && (qr.size - 17) % 4 == 0);
	CHECK(finder(&qr, 0, 0));
	pass_gpd_qr_free(&qr);
}

static void test_too_long(void)
{
	pass_gpd_qr qr = {7, NULL};
	char error[128] = "";
	char *text = malloc(4000);

	if (!text)
		return;
	memset(text, 'a', 3999);
	text[3999] = '\0';
	CHECK(!pass_gpd_qr_encode(&qr, text, error, sizeof(error)));
	CHECK(qr.modules == NULL && qr.size == 0);
	CHECK(strstr(error, "too long") != NULL);
	pass_gpd_qr_free(&qr);
	free(text);
}

/* The number of lines of text and whether each one is width bytes long. */
static int lines(const char *text, size_t width)
{
	int n = 0;

	for (const char *end; (end = strchr(text, '\n')); text = end + 1, n++)
		if ((size_t)(end - text) != width)
			return -1;
	return *text ? -1 : n;
}

static void test_ascii(void)
{
	pass_gpd_qr qr;
	char error[128];
	char *text;
	size_t len;
	int side;

	if (!pass_gpd_qr_encode(&qr, "hello", error, sizeof(error)))
		return;
	side = SIDE(qr);
	len = pass_gpd_qr_ascii(&qr, false, NULL, 0);
	CHECK(len == (size_t)side * (2 * (size_t)side + 1));
	text = malloc(len + 1);
	if (!text)
		return;
	CHECK(pass_gpd_qr_ascii(&qr, false, text, len + 1) == len);
	CHECK(strlen(text) == len);
	CHECK(lines(text, 2 * (size_t)side) == side);
	CHECK(strspn(text, " #\n") == len);
	/* quiet rows, then the finder starts after the quiet columns */
	{
		size_t width = 2 * (size_t)side + 1;

		if (len >= 5 * width) {
			CHECK(text[0] == ' ' && text[width - 2] == ' ');
			CHECK(strncmp(text + 4 * width,
				      "        ##############  ", 24) == 0);
		}
	}

	/* truncated like snprintf */
	{
		char small[10];

		CHECK(pass_gpd_qr_ascii(&qr, false, small, sizeof(small)) ==
		      len);
		CHECK(strlen(small) == sizeof(small) - 1);
	}
	free(text);

	len = pass_gpd_qr_ascii(&qr, true, NULL, 0);
	text = malloc(len + 1);
	if (!text)
		return;
	CHECK(pass_gpd_qr_ascii(&qr, true, text, len + 1) == len);
	/* two module rows per line, one column per module */
	{
		int n = 0;
		const char *p = text;
		const char *end;

		for (; (end = strchr(p, '\n')); p = end + 1, n++) {
			size_t cps = 0;

			for (const char *c = p; c < end; c++)
				cps += ((unsigned char)*c & 0xC0U) != 0x80U;
			CHECK(cps == (size_t)side);
		}
		CHECK(n == (side + 1) / 2);
	}
	/* the first two lines are the quiet zone; the third starts with
	 * four spaces then the full blocks of the finder's top rows */
	{
		const char *third = strchr(strchr(text, '\n') + 1, '\n') + 1;

		CHECK(strspn(text, " \n") == 2 * ((size_t)side + 1) + 4);
		CHECK(strncmp(third, "    █▀▀", 10) == 0);
	}
	{
		const char *p = text;
		bool other = false;

		while (*p) {
			if (strncmp(p, "▀", 3) == 0 ||
			    strncmp(p, "▄", 3) == 0 || strncmp(p, "█", 3) == 0)
				p += 3;
			else if (*p == ' ' || *p == '\n')
				p++;
			else {
				other = true;
				break;
			}
		}
		CHECK(!other);
	}
	free(text);
	pass_gpd_qr_free(&qr);
}

static void test_image(void)
{
	pass_gpd_qr qr;
	ctui_image img;
	char error[128];
	int side;

	if (!pass_gpd_qr_encode(&qr, "hello", error, sizeof(error)))
		return;
	side = SIDE(qr);
	CHECK(!pass_gpd_qr_image(&qr, 0, &img));
	CHECK(!pass_gpd_qr_image(&qr, 65, &img));
	CHECK(pass_gpd_qr_image(&qr, 3, &img));
	CHECK(ctui_image_valid(&img));
	CHECK(img.width == 3 * side && img.height == 3 * side);
	CHECK(img.channels == 3);
	CHECK(img.stride == (size_t)img.width * 3);
	for (int y = 0; y < img.height; y++)
		for (int x = 0; x < img.width; x++) {
			const unsigned char *p =
			    img.pixels + (size_t)y * img.stride + (size_t)x * 3;
			bool dark = pass_gpd_qr_dark(&qr, x / 3 - 4, y / 3 - 4);
			unsigned char want = dark ? 0 : 255;

			if (p[0] != want || p[1] != want || p[2] != want) {
				CHECK(!"pixel colour");
				y = img.height;
				break;
			}
		}
	{
		ctui_rgb white = {255, 255, 255}, black = {0, 0, 0};
		ctui_rgb corner = ctui_image_pixel(&img, 0, 0, black);
		ctui_rgb finder = ctui_image_pixel(&img, 12, 12, white);

		CHECK(corner.r == 255 && corner.g == 255 && corner.b == 255);
		CHECK(finder.r == 0 && finder.g == 0 && finder.b == 0);
	}
	pass_gpd_qr_image_free(&img);
	CHECK(img.pixels == NULL);
	pass_gpd_qr_free(&qr);
	CHECK(!pass_gpd_qr_image(&qr, 1, &img));
}

int main(void)
{
	test_parse();
	test_encode();
	test_too_long();
	test_ascii();
	test_image();
	if (failures) {
		fprintf(stderr, "%d check(s) failed\n", failures);
		return 1;
	}
	puts("all tests passed");
	return 0;
}
