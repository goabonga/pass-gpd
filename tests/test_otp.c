/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Chris <goabonga@pm.me> */

#include "otp.h"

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

/* base32 of the RFC 4226 secret "12345678901234567890". */
#define RFC_SECRET "GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ"

static void set_secret(pass_gpd_otp *otp, const char *secret)
{
	otp->secret_len = strlen(secret);
	memcpy(otp->secret, secret, otp->secret_len);
}

static bool code_is(const pass_gpd_otp *otp, time_t now, const char *want)
{
	char out[16];

	if (!pass_gpd_otp_code(otp, now, out, sizeof(out)))
		return false;
	if (strcmp(out, want) != 0) {
		fprintf(stderr, "code at %lld: got %s, want %s\n",
			(long long)now, out, want);
		return false;
	}
	return true;
}

static void test_rfc4226(void)
{
	static const char *const codes[] = {
	    "755224", "287082", "359152", "969429", "338314",
	    "254676", "287922", "162583", "399871", "520489",
	};
	pass_gpd_otp otp = {0};

	otp.type = PASS_GPD_OTP_HOTP;
	otp.algorithm = PASS_GPD_OTP_SHA1;
	otp.digits = 6;
	set_secret(&otp, "12345678901234567890");
	for (unsigned i = 0; i < 10; i++) {
		otp.counter = i;
		CHECK(code_is(&otp, 0, codes[i]));
	}
	CHECK(pass_gpd_otp_remaining(&otp, 59) == 0);
	pass_gpd_otp_wipe(&otp);
	CHECK(otp.secret_len == 0 && otp.secret[0] == 0);
}

static void test_rfc6238(void)
{
	static const struct {
		long long time;
		const char *codes[3]; /* SHA1, SHA256, SHA512 */
	} vectors[] = {
	    {59LL, {"94287082", "46119246", "90693936"}},
	    {1111111109LL, {"07081804", "68084774", "25091201"}},
	    {1111111111LL, {"14050471", "67062674", "99943326"}},
	    {1234567890LL, {"89005924", "91819424", "93441116"}},
	    {2000000000LL, {"69279037", "90698825", "38618901"}},
	    {20000000000LL, {"65353130", "77737706", "47863826"}},
	};
	static const char *const secrets[] = {
	    "12345678901234567890",
	    "12345678901234567890123456789012",
	    "1234567890123456789012345678901234567890123456789012345678901234",
	};
	static const pass_gpd_otp_algorithm algorithms[] = {
	    PASS_GPD_OTP_SHA1, PASS_GPD_OTP_SHA256, PASS_GPD_OTP_SHA512};

	for (unsigned a = 0; a < 3; a++) {
		pass_gpd_otp otp = {0};

		otp.type = PASS_GPD_OTP_TOTP;
		otp.algorithm = algorithms[a];
		otp.digits = 8;
		otp.period = 30;
		set_secret(&otp, secrets[a]);
		for (size_t i = 0; i < sizeof(vectors) / sizeof(vectors[0]);
		     i++)
			CHECK(code_is(&otp, (time_t)vectors[i].time,
				      vectors[i].codes[a]));
		pass_gpd_otp_wipe(&otp);
	}
}

static void test_code_errors(void)
{
	pass_gpd_otp otp = {0};
	char out[16];

	otp.type = PASS_GPD_OTP_TOTP;
	otp.digits = 6;
	otp.period = 30;
	CHECK(!pass_gpd_otp_code(&otp, 59, out, sizeof(out))); /* no secret */
	set_secret(&otp, "12345678901234567890");
	CHECK(!pass_gpd_otp_code(&otp, -1, out, sizeof(out)));
	CHECK(!pass_gpd_otp_code(&otp, 59, out, 6)); /* no room for NUL */
	CHECK(pass_gpd_otp_code(&otp, 59, out, 7));
	CHECK(!strcmp(out, "287082"));
	otp.digits = 10;
	CHECK(code_is(&otp, 59, "1094287082"));
	otp.digits = 11;
	CHECK(!pass_gpd_otp_code(&otp, 59, out, sizeof(out)));
	pass_gpd_otp_wipe(&otp);
}

static bool decodes_to(const char *in, const char *want)
{
	unsigned char out[64];
	size_t len = 99;

	return pass_gpd_otp_base32_decode(in, out, sizeof(out), &len) &&
	       len == strlen(want) && !memcmp(out, want, len);
}

static void test_base32(void)
{
	unsigned char out[4];
	size_t len;

	/* RFC 4648 section 10. */
	CHECK(decodes_to("", ""));
	CHECK(decodes_to("MY======", "f"));
	CHECK(decodes_to("MZXQ====", "fo"));
	CHECK(decodes_to("MZXW6===", "foo"));
	CHECK(decodes_to("MZXW6YQ=", "foob"));
	CHECK(decodes_to("MZXW6YTB", "fooba"));
	CHECK(decodes_to("MZXW6YTBOI======", "foobar"));
	/* Without padding, lowercase, spaces. */
	CHECK(decodes_to("MY", "f"));
	CHECK(decodes_to("MZXW6YTBOI", "foobar"));
	CHECK(decodes_to("mzxw6ytboi", "foobar"));
	CHECK(decodes_to("mzxw 6ytb oi== ====", "foobar"));
	CHECK(decodes_to(RFC_SECRET, "12345678901234567890"));
	/* Invalid characters, lengths and padding. */
	CHECK(!pass_gpd_otp_base32_decode("MZXW1YTB", out, sizeof(out), &len));
	CHECK(!pass_gpd_otp_base32_decode("MZXW8", out, sizeof(out), &len));
	CHECK(!pass_gpd_otp_base32_decode("MZ-X", out, sizeof(out), &len));
	CHECK(!pass_gpd_otp_base32_decode("M", out, sizeof(out), &len));
	CHECK(!pass_gpd_otp_base32_decode("MZX", out, sizeof(out), &len));
	CHECK(!pass_gpd_otp_base32_decode("MY=A", out, sizeof(out), &len));
	CHECK(!pass_gpd_otp_base32_decode("MY==", out, sizeof(out), &len));
	CHECK(!pass_gpd_otp_base32_decode("========", out, sizeof(out), &len));
	/* Too small an output. */
	CHECK(!pass_gpd_otp_base32_decode("MZXW6YTB", out, sizeof(out), &len));
	CHECK(pass_gpd_otp_base32_decode("MZXW6YQ=", out, sizeof(out), &len));
	CHECK(len == 4 && !memcmp(out, "foob", 4));
}

static void test_parse(void)
{
	pass_gpd_otp otp;
	char error[128];

	/* Defaults. */
	CHECK(pass_gpd_otp_parse(&otp,
				 "otpauth://totp/alice?secret=" RFC_SECRET,
				 error, sizeof(error)));
	CHECK(otp.type == PASS_GPD_OTP_TOTP);
	CHECK(otp.algorithm == PASS_GPD_OTP_SHA1);
	CHECK(otp.digits == 6 && otp.period == 30);
	CHECK(otp.secret_len == 20 &&
	      !memcmp(otp.secret, "12345678901234567890", 20));
	CHECK(!strcmp(otp.account, "alice") && !otp.issuer[0]);
	CHECK(code_is(&otp, 59, "287082"));

	/* Label issuer:account, all parameters, case-insensitive names. */
	CHECK(pass_gpd_otp_parse(&otp,
				 "otpauth://totp/Example:alice@example.com"
				 "?SECRET=" RFC_SECRET
				 "&Algorithm=sha256&digits=8&period=60&foo=bar",
				 error, sizeof(error)));
	CHECK(!strcmp(otp.issuer, "Example"));
	CHECK(!strcmp(otp.account, "alice@example.com"));
	CHECK(otp.algorithm == PASS_GPD_OTP_SHA256);
	CHECK(otp.digits == 8 && otp.period == 60);

	/* Percent-encoding and the issuer parameter. */
	CHECK(pass_gpd_otp_parse(&otp,
				 "otpauth://totp/ACME%20Co%3A%20john%40acme.org"
				 "?secret=gezd%20gnbv&issuer=ACME%20Corp",
				 error, sizeof(error)));
	CHECK(!strcmp(otp.issuer, "ACME Corp"));
	CHECK(!strcmp(otp.account, "john@acme.org"));
	CHECK(otp.secret_len == 5 && !memcmp(otp.secret, "12345", 5));
	CHECK(pass_gpd_otp_parse(&otp,
				 "otpauth://totp/bob?issuer=Site&secret=MY",
				 error, sizeof(error)));
	CHECK(!strcmp(otp.issuer, "Site") && !strcmp(otp.account, "bob"));

	/* HOTP. */
	CHECK(pass_gpd_otp_parse(
	    &otp, "otpauth://hotp/x?secret=" RFC_SECRET "&counter=9", error,
	    sizeof(error)));
	CHECK(otp.type == PASS_GPD_OTP_HOTP && otp.counter == 9);
	CHECK(code_is(&otp, 0, "520489"));
	CHECK(pass_gpd_otp_remaining(&otp, 10) == 0);

	/* Errors. */
	error[0] = '\0';
	CHECK(!pass_gpd_otp_parse(&otp, "otpauth://totp/x?issuer=a", error,
				  sizeof(error)));
	CHECK(strstr(error, "missing secret"));
	CHECK(otp.secret_len == 0);
	CHECK(!pass_gpd_otp_parse(&otp, "otpauth://totp/x?secret=MZ1", error,
				  sizeof(error)));
	CHECK(strstr(error, "secret"));
	CHECK(!pass_gpd_otp_parse(&otp, "otpauth://totp/x?secret=", error,
				  sizeof(error)));
	CHECK(!pass_gpd_otp_parse(&otp,
				  "otpauth://totp/x?secret=MY&algorithm=MD5",
				  error, sizeof(error)));
	CHECK(strstr(error, "algorithm"));
	CHECK(!pass_gpd_otp_parse(&otp, "otpauth://totp/x?secret=MY&digits=5",
				  error, sizeof(error)));
	CHECK(strstr(error, "digits"));
	CHECK(!pass_gpd_otp_parse(&otp, "otpauth://totp/x?secret=MY&digits=11",
				  error, sizeof(error)));
	CHECK(!pass_gpd_otp_parse(&otp, "otpauth://totp/x?secret=MY&digits=6x",
				  error, sizeof(error)));
	CHECK(!pass_gpd_otp_parse(&otp, "otpauth://totp/x?secret=MY&period=0",
				  error, sizeof(error)));
	CHECK(strstr(error, "period"));
	CHECK(!pass_gpd_otp_parse(&otp, "otpauth://hotp/x?secret=MY", error,
				  sizeof(error)));
	CHECK(strstr(error, "counter"));
	CHECK(!pass_gpd_otp_parse(&otp, "otpauth://hotp/x?secret=MY&counter=-1",
				  error, sizeof(error)));
	CHECK(!pass_gpd_otp_parse(&otp, "otpauth://motp/x?secret=MY", error,
				  sizeof(error)));
	CHECK(strstr(error, "type"));
	CHECK(!pass_gpd_otp_parse(&otp, "https://example.com/?secret=MY", error,
				  sizeof(error)));
	CHECK(!pass_gpd_otp_parse(&otp, "otpauth://totp/a%2?secret=MY", error,
				  sizeof(error)));
	CHECK(strstr(error, "label"));
	CHECK(!pass_gpd_otp_parse(&otp, "otpauth://totp/x?secret=M%ZZ", error,
				  sizeof(error)));
	pass_gpd_otp_wipe(&otp);
}

static void test_remaining(void)
{
	pass_gpd_otp otp = {0};

	otp.type = PASS_GPD_OTP_TOTP;
	otp.period = 30;
	CHECK(pass_gpd_otp_remaining(&otp, 0) == 30);
	CHECK(pass_gpd_otp_remaining(&otp, 1) == 29);
	CHECK(pass_gpd_otp_remaining(&otp, 29) == 1);
	CHECK(pass_gpd_otp_remaining(&otp, 30) == 30);
	CHECK(pass_gpd_otp_remaining(&otp, 59) == 1);
	otp.period = 60;
	CHECK(pass_gpd_otp_remaining(&otp, 1234567890) == 30);
}

static void test_find(void)
{
	const char *entry = "hunter2\nlogin: alice\n"
			    "otpauth://totp/a?secret=MY\r\n"
			    "otpauth://totp/b?secret=MZXQ\n";
	const char *uri;
	size_t len = 0;

	uri = pass_gpd_otp_find(entry, &len);
	CHECK(uri == strstr(entry, "otpauth://totp/a"));
	CHECK(len == strlen("otpauth://totp/a?secret=MY"));
	uri = pass_gpd_otp_find("otpauth://totp/c?secret=MY", &len);
	CHECK(uri && len == strlen("otpauth://totp/c?secret=MY"));
	CHECK(!pass_gpd_otp_find("hunter2\n url: otpauth://totp/x\n", &len));
	CHECK(!pass_gpd_otp_find("", &len));
	CHECK(!pass_gpd_otp_find("password\n", &len));
}

static void test_increment(void)
{
	char out[128];

	CHECK(pass_gpd_otp_increment("pw\notpauth://hotp/x?secret=MY&counter=9"
				     "&digits=6\nnote\n",
				     out, sizeof(out)));
	CHECK(!strcmp(out, "pw\notpauth://hotp/x?secret=MY&counter=10"
			   "&digits=6\nnote\n"));
	CHECK(pass_gpd_otp_increment("otpauth://hotp/x?COUNTER=0&secret=MY",
				     out, sizeof(out)));
	CHECK(!strcmp(out, "otpauth://hotp/x?COUNTER=1&secret=MY"));
	/* The result is parsed back with the new counter. */
	{
		pass_gpd_otp otp;
		char error[64];

		CHECK(pass_gpd_otp_parse(&otp, out, error, sizeof(error)));
		CHECK(otp.counter == 1);
		pass_gpd_otp_wipe(&otp);
	}
	/* Too small: "otpauth://hotp/x?counter=10" needs 28 bytes. */
	CHECK(!pass_gpd_otp_increment("otpauth://hotp/x?counter=9", out, 27));
	CHECK(pass_gpd_otp_increment("otpauth://hotp/x?counter=9", out, 28));
	CHECK(!strcmp(out, "otpauth://hotp/x?counter=10"));
	CHECK(!pass_gpd_otp_increment("otpauth://totp/x?secret=MY&counter=1",
				      out, sizeof(out)));
	CHECK(!pass_gpd_otp_increment("otpauth://hotp/x?secret=MY", out,
				      sizeof(out)));
	CHECK(!pass_gpd_otp_increment("otpauth://hotp/x?counter=", out,
				      sizeof(out)));
	CHECK(!pass_gpd_otp_increment("otpauth://hotp/x?counter="
				      "18446744073709551615",
				      out, sizeof(out)));
	CHECK(!pass_gpd_otp_increment("no uri here\n", out, sizeof(out)));
}

/* pass_gpd_otp_set() of text, checked against want and its replacement. */
static bool set_is(const char *text, const char *uri, const char *want,
		   bool replaced)
{
	char out[256];
	bool r = !replaced;
	size_t n =
	    pass_gpd_otp_set(text, strlen(text), uri, out, sizeof(out), &r);

	return n == strlen(want) && !strcmp(out, want) && r == replaced;
}

static void test_set(void)
{
	const char *uri = "otpauth://totp/n?secret=MY";
	char small[8] = "kept";
	bool replaced = true;

	/* A new entry, like pass otp insert. */
	CHECK(set_is("", uri, "otpauth://totp/n?secret=MY\n", false));
	CHECK(set_is("\n\n", uri, "otpauth://totp/n?secret=MY\n", false));
	/* Appended after the password and the metadata, like pass otp append.
	 */
	CHECK(set_is("hunter2\nlogin: me\n\n", uri,
		     "hunter2\nlogin: me\notpauth://totp/n?secret=MY\n",
		     false));
	CHECK(set_is("hunter2", uri, "hunter2\notpauth://totp/n?secret=MY\n",
		     false));
	/* Every otpauth:// line replaced, the other lines kept. */
	CHECK(set_is("pw\notpauth://hotp/o?secret=MZ&counter=1\r\nurl: x\n"
		     "otpauth://totp/p?secret=MZ\n",
		     uri,
		     "pw\notpauth://totp/n?secret=MY\nurl: x\n"
		     "otpauth://totp/n?secret=MY\n",
		     true));
	CHECK(set_is("otpauth://totp/old?secret=MZ\n", uri,
		     "otpauth://totp/n?secret=MY\n", true));
	/* " otpauth://" is not an OTP line. */
	CHECK(set_is("pw\n otpauth://x\n", uri,
		     "pw\n otpauth://x\notpauth://totp/n?secret=MY\n", false));
	/* Only counted when out is too small or NULL. */
	CHECK(pass_gpd_otp_set("pw\n", 3, uri, small, sizeof(small),
			       &replaced) == strlen(uri) + 4);
	CHECK(!strcmp(small, "kept") && !replaced);
	CHECK(pass_gpd_otp_set("pw\n", 3, uri, NULL, 0, NULL) ==
	      strlen(uri) + 4);
}

int main(void)
{
	test_rfc4226();
	test_rfc6238();
	test_code_errors();
	test_base32();
	test_parse();
	test_remaining();
	test_find();
	test_increment();
	test_set();
	if (failures) {
		fprintf(stderr, "%d check(s) failed\n", failures);
		return 1;
	}
	puts("all tests passed");
	return 0;
}
