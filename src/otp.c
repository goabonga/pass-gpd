/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Chris <goabonga@pm.me> */

/* explicit_bzero() */
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "otp.h"

#include <gcrypt.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

static const char scheme[] = "otpauth://";
#define SCHEME_LEN (sizeof(scheme) - 1)

__attribute__((format(printf, 3, 4))) static void
set_error(char *error, size_t cap, const char *fmt, ...)
{
	va_list ap;

	if (!error || !cap)
		return;
	va_start(ap, fmt);
	vsnprintf(error, cap, fmt, ap);
	va_end(ap);
}

static int hex_value(int c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

/* Percent-decodes the n bytes of in to out (cap bytes with the NUL). */
static bool percent_decode(const char *in, size_t n, char *out, size_t cap)
{
	size_t o = 0;

	for (size_t i = 0; i < n; i++) {
		int c = (unsigned char)in[i];

		if (c == '%') {
			int hi, lo;

			if (n - i < 3)
				return false;
			hi = hex_value((unsigned char)in[i + 1]);
			lo = hex_value((unsigned char)in[i + 2]);
			if (hi < 0 || lo < 0)
				return false;
			c = hi * 16 + lo;
			i += 2;
		}
		if (c == 0 || o + 1 >= cap)
			return false;
		out[o++] = (char)c;
	}
	out[o] = '\0';
	return true;
}

/* A decimal number made of the n digits of s, without overflow. */
static bool parse_uint(const char *s, size_t n, uint64_t *value)
{
	uint64_t v = 0;

	if (!n)
		return false;
	for (size_t i = 0; i < n; i++) {
		unsigned d;

		if (s[i] < '0' || s[i] > '9')
			return false;
		d = (unsigned)(s[i] - '0');
		if (v > (UINT64_MAX - d) / 10)
			return false;
		v = v * 10 + d;
	}
	*value = v;
	return true;
}

static bool copy(char *dst, size_t cap, const char *src)
{
	size_t n = strlen(src);

	if (n >= cap)
		return false;
	memcpy(dst, src, n + 1);
	return true;
}

static bool name_is(const char *name, size_t n, const char *want)
{
	return strlen(want) == n && !strncasecmp(name, want, n);
}

bool pass_gpd_otp_base32_decode(const char *in, unsigned char *out, size_t cap,
				size_t *len)
{
	unsigned buffer = 0, bits = 0;
	size_t n = 0, chars = 0, pad = 0, rest;
	bool ok = false;

	*len = 0;
	for (; *in; in++) {
		int c = (unsigned char)*in, v;

		if (c == ' ' || c == '\t')
			continue;
		if (c == '=') {
			pad++;
			continue;
		}
		if (pad)
			goto out; /* data after the padding */
		if (c >= 'a' && c <= 'z')
			c -= 'a' - 'A';
		if (c >= 'A' && c <= 'Z')
			v = c - 'A';
		else if (c >= '2' && c <= '7')
			v = c - '2' + 26;
		else
			goto out;
		buffer = ((buffer << 5U) | (unsigned)v) & 0xffffU;
		bits += 5;
		chars++;
		if (bits >= 8) {
			bits -= 8;
			if (n >= cap)
				goto out;
			out[n++] = (unsigned char)(buffer >> bits);
		}
	}
	/* 1, 3 or 6 characters in the last group cannot encode whole bytes. */
	rest = chars % 8;
	if (rest == 1 || rest == 3 || rest == 6)
		goto out;
	if (pad && (rest == 0 || (chars + pad) % 8))
		goto out;
	*len = n;
	ok = true;
out:
	if (!ok)
		explicit_bzero(out, n);
	explicit_bzero(&buffer, sizeof(buffer));
	return ok;
}

static bool set_param(pass_gpd_otp *otp, const char *name, size_t n,
		      const char *value, bool *has_secret, bool *has_counter,
		      char *error, size_t cap)
{
	uint64_t v;

	if (name_is(name, n, "secret")) {
		if (!pass_gpd_otp_base32_decode(value, otp->secret,
						sizeof(otp->secret),
						&otp->secret_len)) {
			set_error(error, cap,
				  "invalid secret: not base32 or longer than "
				  "%d bytes",
				  PASS_GPD_OTP_SECRET_MAX);
			return false;
		}
		if (!otp->secret_len) {
			set_error(error, cap, "empty secret");
			return false;
		}
		*has_secret = true;
	} else if (name_is(name, n, "issuer")) {
		if (!copy(otp->issuer, sizeof(otp->issuer), value)) {
			set_error(error, cap, "issuer too long");
			return false;
		}
	} else if (name_is(name, n, "algorithm")) {
		if (!strcasecmp(value, "SHA1")) {
			otp->algorithm = PASS_GPD_OTP_SHA1;
		} else if (!strcasecmp(value, "SHA256")) {
			otp->algorithm = PASS_GPD_OTP_SHA256;
		} else if (!strcasecmp(value, "SHA512")) {
			otp->algorithm = PASS_GPD_OTP_SHA512;
		} else {
			set_error(error, cap,
				  "unsupported algorithm \"%.32s\", expected "
				  "SHA1, SHA256 or SHA512",
				  value);
			return false;
		}
	} else if (name_is(name, n, "digits")) {
		if (!parse_uint(value, strlen(value), &v) ||
		    v < PASS_GPD_OTP_DIGITS_MIN ||
		    v > PASS_GPD_OTP_DIGITS_MAX) {
			set_error(
			    error, cap, "digits must be between %d and %d",
			    PASS_GPD_OTP_DIGITS_MIN, PASS_GPD_OTP_DIGITS_MAX);
			return false;
		}
		otp->digits = (unsigned)v;
	} else if (name_is(name, n, "period")) {
		if (!parse_uint(value, strlen(value), &v) || !v ||
		    v > UINT_MAX) {
			set_error(error, cap,
				  "period must be a positive number of "
				  "seconds");
			return false;
		}
		otp->period = (unsigned)v;
	} else if (name_is(name, n, "counter")) {
		if (!parse_uint(value, strlen(value), &otp->counter)) {
			set_error(error, cap,
				  "counter must be a non-negative number");
			return false;
		}
		*has_counter = true;
	}
	return true;
}

static bool parse_label(pass_gpd_otp *otp, const char *label, char *error,
			size_t cap)
{
	const char *colon = strchr(label, ':'), *account = label;

	if (colon) {
		size_t n = (size_t)(colon - label);

		if (n >= sizeof(otp->issuer)) {
			set_error(error, cap, "issuer too long");
			return false;
		}
		memcpy(otp->issuer, label, n);
		otp->issuer[n] = '\0';
		account = colon + 1;
		while (*account == ' ')
			account++;
	}
	if (!copy(otp->account, sizeof(otp->account), account)) {
		set_error(error, cap, "account too long");
		return false;
	}
	return true;
}

bool pass_gpd_otp_parse(pass_gpd_otp *otp, const char *uri, char *error,
			size_t cap)
{
	char label[256], value[512];
	const char *p, *end;
	bool has_secret = false, has_counter = false, ok = false;

	memset(otp, 0, sizeof(*otp));
	otp->algorithm = PASS_GPD_OTP_SHA1;
	otp->digits = 6;
	otp->period = 30;
	label[0] = value[0] = '\0';

	if (strncasecmp(uri, scheme, SCHEME_LEN) != 0) {
		set_error(error, cap, "not an otpauth:// URI");
		goto out;
	}
	p = uri + SCHEME_LEN;
	if (!strncasecmp(p, "totp/", 5)) {
		otp->type = PASS_GPD_OTP_TOTP;
	} else if (!strncasecmp(p, "hotp/", 5)) {
		otp->type = PASS_GPD_OTP_HOTP;
	} else {
		set_error(error, cap,
			  "unknown OTP type, expected totp or hotp");
		goto out;
	}
	p += 5;
	end = p + strcspn(p, "?#\r\n");
	if (!percent_decode(p, (size_t)(end - p), label, sizeof(label))) {
		set_error(error, cap, "invalid label");
		goto out;
	}
	if (!parse_label(otp, label, error, cap))
		goto out;

	if (*end == '?') {
		const char *q = end + 1, *qend = q + strcspn(q, "#\r\n");

		while (q < qend) {
			const char *amp = memchr(q, '&', (size_t)(qend - q));
			const char *eq, *v;

			if (!amp)
				amp = qend;
			eq = memchr(q, '=', (size_t)(amp - q));
			v = eq ? eq + 1 : amp;
			if (!percent_decode(v, (size_t)(amp - v), value,
					    sizeof(value))) {
				set_error(error, cap,
					  "invalid parameter value");
				goto out;
			}
			if (!set_param(otp, q, (size_t)((eq ? eq : amp) - q),
				       value, &has_secret, &has_counter, error,
				       cap))
				goto out;
			explicit_bzero(value, sizeof(value));
			if (amp == qend)
				break;
			q = amp + 1;
		}
	}
	if (!has_secret) {
		set_error(error, cap, "missing secret");
		goto out;
	}
	if (otp->type == PASS_GPD_OTP_HOTP && !has_counter) {
		set_error(error, cap, "HOTP URI without counter");
		goto out;
	}
	ok = true;
out:
	explicit_bzero(label, sizeof(label));
	explicit_bzero(value, sizeof(value));
	if (!ok)
		pass_gpd_otp_wipe(otp);
	return ok;
}

static void init_gcrypt(void)
{
	static bool done;

	if (done)
		return;
	done = true;
	gcry_check_version(NULL);
	if (!gcry_control(GCRYCTL_INITIALIZATION_FINISHED_P))
		gcry_control(GCRYCTL_INITIALIZATION_FINISHED, 0);
}

static bool hotp(const pass_gpd_otp *otp, uint64_t counter, char *out,
		 size_t cap)
{
	unsigned char msg[8], mac[64];
	size_t mac_len = sizeof(mac);
	gcry_mac_hd_t h;
	int algo;
	bool ok;

	switch (otp->algorithm) {
	case PASS_GPD_OTP_SHA1:
		algo = GCRY_MAC_HMAC_SHA1;
		break;
	case PASS_GPD_OTP_SHA256:
		algo = GCRY_MAC_HMAC_SHA256;
		break;
	case PASS_GPD_OTP_SHA512:
		algo = GCRY_MAC_HMAC_SHA512;
		break;
	default:
		return false;
	}
	if (!otp->secret_len || otp->secret_len > sizeof(otp->secret) ||
	    otp->digits < PASS_GPD_OTP_DIGITS_MIN ||
	    otp->digits > PASS_GPD_OTP_DIGITS_MAX || cap <= otp->digits)
		return false;
	init_gcrypt();
	for (unsigned i = 0; i < 8; i++)
		msg[7 - i] = (unsigned char)(counter >> (8U * i));
	if (gcry_mac_open(&h, algo, 0, NULL))
		return false;
	ok = !gcry_mac_setkey(h, otp->secret, otp->secret_len) &&
	     !gcry_mac_write(h, msg, sizeof(msg)) &&
	     !gcry_mac_read(h, mac, &mac_len) && mac_len >= 20;
	gcry_mac_close(h);
	if (ok) {
		/* RFC 4226 section 5.3, dynamic truncation. */
		unsigned offset = mac[mac_len - 1] & 0xfU;
		uint64_t bin = ((uint64_t)(mac[offset] & 0x7fU) << 24U) |
			       ((uint64_t)mac[offset + 1] << 16U) |
			       ((uint64_t)mac[offset + 2] << 8U) |
			       (uint64_t)mac[offset + 3];
		uint64_t mod = 1;

		for (unsigned i = 0; i < otp->digits; i++)
			mod *= 10;
		snprintf(out, cap, "%0*llu", (int)otp->digits,
			 (unsigned long long)(bin % mod));
		explicit_bzero(&bin, sizeof(bin));
	}
	explicit_bzero(msg, sizeof(msg));
	explicit_bzero(mac, sizeof(mac));
	return ok;
}

bool pass_gpd_otp_code(const pass_gpd_otp *otp, time_t now, char *out,
		       size_t cap)
{
	if (otp->type == PASS_GPD_OTP_HOTP)
		return hotp(otp, otp->counter, out, cap);
	if (now < 0 || !otp->period)
		return false;
	return hotp(otp, (uint64_t)now / otp->period, out, cap);
}

unsigned pass_gpd_otp_remaining(const pass_gpd_otp *otp, time_t now)
{
	long long r;

	if (otp->type != PASS_GPD_OTP_TOTP || !otp->period)
		return 0;
	r = (long long)now % (long long)otp->period;
	if (r < 0)
		r += otp->period;
	return otp->period - (unsigned)r;
}

const char *pass_gpd_otp_find(const char *entry, size_t *len)
{
	const char *line = entry;

	while (line) {
		size_t n = strcspn(line, "\n");

		if (!strncmp(line, scheme, SCHEME_LEN)) {
			if (n && line[n - 1] == '\r')
				n--;
			if (len)
				*len = n;
			return line;
		}
		line = line[n] ? line + n + 1 : NULL;
	}
	return NULL;
}

bool pass_gpd_otp_increment(const char *entry, char *out, size_t cap)
{
	const char *uri, *q, *end, *digits = NULL, *after;
	size_t n, dlen = 0, head, tail;
	uint64_t counter;
	char number[24];
	int len;

	uri = pass_gpd_otp_find(entry, &n);
	if (!uri || n < SCHEME_LEN + 5 ||
	    strncasecmp(uri + SCHEME_LEN, "hotp/", 5) != 0)
		return false;
	q = memchr(uri, '?', n);
	if (!q)
		return false;
	end = memchr(q, '#', (size_t)(uri + n - q));
	if (!end)
		end = uri + n;
	/* The last counter wins, as in pass_gpd_otp_parse(). */
	for (const char *p = q + 1; p < end;) {
		const char *amp = memchr(p, '&', (size_t)(end - p));

		if (!amp)
			amp = end;
		if ((size_t)(amp - p) >= 8 && !strncasecmp(p, "counter=", 8)) {
			digits = p + 8;
			dlen = (size_t)(amp - digits);
		}
		p = amp + 1;
	}
	if (!digits || !parse_uint(digits, dlen, &counter) ||
	    counter == UINT64_MAX)
		return false;
	counter++;
	len = snprintf(number, sizeof(number), "%llu",
		       (unsigned long long)counter);
	if (len < 0)
		return false;
	head = (size_t)(digits - entry);
	after = digits + dlen;
	tail = strlen(after);
	if (head + (size_t)len + tail >= cap)
		return false;
	memcpy(out, entry, head);
	memcpy(out + head, number, (size_t)len);
	memcpy(out + head + (size_t)len, after, tail + 1);
	return true;
}

/* Puts n bytes at out + *at when they fit in cap; *at counts them all. */
static void put(char *out, size_t cap, size_t *at, const char *s, size_t n)
{
	if (out && *at + n < cap)
		memcpy(out + *at, s, n);
	*at += n;
}

/* The text of pass_gpd_otp_set() in out (NULL: only counted). */
static size_t set_uri(const char *entry, size_t len, const char *uri, char *out,
		      size_t cap, bool *replaced)
{
	size_t at = 0, ulen = strlen(uri);
	bool found = false;

	while (len && entry[len - 1] == '\n')
		len--;
	for (size_t i = 0; i < len;) {
		const char *nl = memchr(entry + i, '\n', len - i);
		size_t n = nl ? (size_t)(nl - (entry + i)) : len - i;

		if (n >= SCHEME_LEN &&
		    !strncmp(entry + i, scheme, SCHEME_LEN)) {
			put(out, cap, &at, uri, ulen);
			found = true;
		} else {
			put(out, cap, &at, entry + i, n);
		}
		i += n;
		if (i < len) {
			put(out, cap, &at, "\n", 1);
			i++;
		}
	}
	if (!found) {
		if (len)
			put(out, cap, &at, "\n", 1);
		put(out, cap, &at, uri, ulen);
	}
	put(out, cap, &at, "\n", 1);
	*replaced = found;
	return at;
}

size_t pass_gpd_otp_set(const char *entry, size_t len, const char *uri,
			char *out, size_t cap, bool *replaced)
{
	bool found;
	size_t need = set_uri(entry, len, uri, NULL, 0, &found);

	if (replaced)
		*replaced = found;
	if (out && need < cap) {
		set_uri(entry, len, uri, out, cap, &found);
		out[need] = '\0';
	}
	return need;
}

void pass_gpd_otp_wipe(pass_gpd_otp *otp)
{
	explicit_bzero(otp, sizeof(*otp));
}
