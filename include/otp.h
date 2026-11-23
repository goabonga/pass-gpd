/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Chris <goabonga@pm.me> */

#ifndef PASS_GPD_OTP_H
#define PASS_GPD_OTP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

#define PASS_GPD_OTP_SECRET_MAX 128
#define PASS_GPD_OTP_DIGITS_MIN 6
#define PASS_GPD_OTP_DIGITS_MAX 10

typedef enum pass_gpd_otp_type {
	PASS_GPD_OTP_TOTP, /* time based, RFC 6238 */
	PASS_GPD_OTP_HOTP  /* counter based, RFC 4226 */
} pass_gpd_otp_type;

typedef enum pass_gpd_otp_algorithm {
	PASS_GPD_OTP_SHA1,
	PASS_GPD_OTP_SHA256,
	PASS_GPD_OTP_SHA512
} pass_gpd_otp_algorithm;

typedef struct pass_gpd_otp {
	pass_gpd_otp_type type;
	pass_gpd_otp_algorithm algorithm;
	unsigned digits;  /* 6 to 10 */
	unsigned period;  /* seconds, TOTP only */
	uint64_t counter; /* HOTP only */
	unsigned char secret[PASS_GPD_OTP_SECRET_MAX];
	size_t secret_len;
	char issuer[128], account[128]; /* empty when absent */
} pass_gpd_otp;

/*
 * Parses otpauth://totp/LABEL?secret=... or otpauth://hotp/LABEL?...
 * (the Key URI format used by pass-otp). The label is percent-decoded and
 * split at its first ':' into issuer and account; an issuer parameter
 * overrides the one of the label. Parameter names are case-insensitive,
 * values are percent-decoded and unknown parameters are ignored. secret
 * (base32) is required, and counter too for HOTP; algorithm (SHA1, SHA256,
 * SHA512), digits (6 to 10) and period default to SHA1, 6 and 30. False with
 * a message in error when the URI is invalid; otp is then wiped.
 */
bool pass_gpd_otp_parse(pass_gpd_otp *otp, const char *uri, char *error,
			size_t cap);

/*
 * Decodes RFC 4648 base32: case-insensitive, spaces ignored, '=' padding
 * optional. Writes at most cap bytes to out and their count to len. False on
 * an invalid character, length or padding, or when out is too small.
 */
bool pass_gpd_otp_base32_decode(const char *in, unsigned char *out, size_t cap,
				size_t *len);

/*
 * The current code, zero-padded to otp->digits, in out (cap must hold the
 * digits and the terminating NUL). TOTP uses the counter floor(now / period),
 * HOTP uses otp->counter. False on a negative time or a too small buffer.
 */
bool pass_gpd_otp_code(const pass_gpd_otp *otp, time_t now, char *out,
		       size_t cap);

/* The seconds left before the TOTP code changes (1 to period), 0 for HOTP. */
unsigned pass_gpd_otp_remaining(const pass_gpd_otp *otp, time_t now);

/*
 * The first line of a decrypted pass entry that starts with otpauth://, and
 * its length without the line ending in len; NULL when there is none.
 */
const char *pass_gpd_otp_find(const char *entry, size_t *len);

/*
 * Copies entry to out (cap bytes with the NUL) with the counter parameter of
 * its HOTP URI incremented, as pass-otp does after showing a HOTP code. False
 * when the entry has no HOTP URI with a counter, the counter would overflow
 * or out is too small.
 */
bool pass_gpd_otp_increment(const char *entry, char *out, size_t cap);

/*
 * The len bytes of entry with uri set as its OTP secret, like pass otp
 * append (and pass otp insert for an empty entry): every otpauth:// line is
 * replaced by uri (*replaced is then true), or else uri is added as a new
 * last line; the final line endings are trimmed and one is added. Writes
 * the text and its NUL to out when they fit in cap bytes (out may be NULL)
 * and returns its length, like snprintf().
 */
size_t pass_gpd_otp_set(const char *entry, size_t len, const char *uri,
			char *out, size_t cap, bool *replaced);

/* Erases the secret and the whole structure. */
void pass_gpd_otp_wipe(pass_gpd_otp *otp);

#endif /* PASS_GPD_OTP_H */
