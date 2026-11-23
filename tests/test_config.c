/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Chris <goabonga@pm.me> */

#include "config.h"

#include <curses.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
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

static char home[] = "/tmp/pass-gpd-config-XXXXXX";
static char folder[64], path[96];

static bool load(const char *text, pass_gpd_config *c, char *error, size_t cap)
{
	FILE *f = fopen(path, "w");

	pass_gpd_config_default(c);
	if (!f)
		return false;
	fputs(text, f);
	fclose(f);
	return pass_gpd_config_load(c, error, cap);
}

static void test_key_names(void)
{
	CHECK(pass_gpd_config_key("Ctrl+Q") == 17);
	CHECK(pass_gpd_config_key("ctrl+q") == 17);
	CHECK(pass_gpd_config_key("F1") == KEY_F(1));
	CHECK(pass_gpd_config_key("F24") == KEY_F(24));
	CHECK(pass_gpd_config_key("PageDown") == KEY_NPAGE);
	CHECK(pass_gpd_config_key("Enter") == '\n');
	CHECK(pass_gpd_config_key("?") == '?');
	CHECK(pass_gpd_config_key("F25") == -1);
	CHECK(pass_gpd_config_key("Hyper+X") == -1);
	CHECK(pass_gpd_config_key("") == -1);
}

static void test_defaults(void)
{
	pass_gpd_config c;

	pass_gpd_config_default(&c);
	CHECK(pass_gpd_config_action(&c, 'q') == PASS_GPD_ACT_QUIT);
	CHECK(pass_gpd_config_action(&c, 17) == PASS_GPD_ACT_QUIT);
	CHECK(pass_gpd_config_action(&c, KEY_F(1)) == PASS_GPD_ACT_HELP);
	CHECK(pass_gpd_config_action(&c, '?') == PASS_GPD_ACT_HELP);
	CHECK(pass_gpd_config_action(&c, 'x') == PASS_GPD_ACT_COUNT);
	CHECK(strcmp(c.bindings[PASS_GPD_ACT_HELP].label, "F1 / ?") == 0);
	CHECK(strcmp(c.bindings[PASS_GPD_ACT_QUIT].label, "q / Ctrl+Q") == 0);
	CHECK(c.foreground == -1 && c.background == -1);
	CHECK(pass_gpd_config_action(&c, '\n') == PASS_GPD_ACT_OPEN);
	CHECK(pass_gpd_config_action(&c, '\r') == PASS_GPD_ACT_OPEN);
	CHECK(pass_gpd_config_action(&c, '/') == PASS_GPD_ACT_FILTER);
	CHECK(pass_gpd_config_action(&c, 'r') == PASS_GPD_ACT_REVEAL);
	CHECK(strcmp(pass_gpd_config_action_name(PASS_GPD_ACT_REVEAL),
		     "reveal") == 0);
	CHECK(c.pinentry == PASS_GPD_GPG_PINENTRY_INTERNAL);
	CHECK(pass_gpd_config_action(&c, 'c') == PASS_GPD_ACT_COPY);
	CHECK(c.clipboard_timeout == 45);
	CHECK(c.git_enabled);
	CHECK(pass_gpd_config_action(&c, 'a') == PASS_GPD_ACT_ADD);
	CHECK(pass_gpd_config_action(&c, 'e') == PASS_GPD_ACT_EDIT);
	CHECK(pass_gpd_config_action(&c, 'm') == PASS_GPD_ACT_RENAME);
	CHECK(pass_gpd_config_action(&c, 'd') == PASS_GPD_ACT_DELETE);
	CHECK(pass_gpd_config_action(&c, 19) == PASS_GPD_ACT_SAVE);
	CHECK(c.generate_length == 25 && c.generate_symbols);
	CHECK(pass_gpd_config_action(&c, 'o') == PASS_GPD_ACT_OTP);
	CHECK(pass_gpd_config_action(&c, 'A') == PASS_GPD_ACT_ADD_OTP);
	CHECK(strcmp(pass_gpd_config_action_name(PASS_GPD_ACT_ADD_OTP),
		     "add_otp") == 0);
	CHECK(pass_gpd_config_action(&c, 's') == PASS_GPD_ACT_SHARE);
	CHECK(c.share_ttl == 60 && c.share_address[0] == '\0');
	CHECK(c.qr_graphics == PASS_GPD_QR_AUTO);
}

static void test_share(void)
{
	pass_gpd_config c;
	char error[256] = "";
	static const struct {
		const char *name;
		pass_gpd_qr_graphics g;
	} graphics[] = {{"auto", PASS_GPD_QR_AUTO},
			{"kitty", PASS_GPD_QR_KITTY},
			{"sixel", PASS_GPD_QR_SIXEL},
			{"ascii", PASS_GPD_QR_ASCII}};

	CHECK(load("[share]\nttl = 120\naddress = \"192.168.1.2\"\n", &c, error,
		   sizeof(error)));
	CHECK(c.share_ttl == 120);
	CHECK(strcmp(c.share_address, "192.168.1.2") == 0);
	for (size_t i = 0; i < sizeof(graphics) / sizeof(graphics[0]); i++) {
		char text[64];
		snprintf(text, sizeof(text), "[qr]\ngraphics = \"%s\"\n",
			 graphics[i].name);
		CHECK(load(text, &c, error, sizeof(error)));
		CHECK(c.qr_graphics == graphics[i].g);
	}
}

static void test_generate(void)
{
	pass_gpd_config c;
	char error[256] = "";

	CHECK(load("[generate]\nlength = 40\nsymbols = false\n", &c, error,
		   sizeof(error)));
	CHECK(c.generate_length == 40 && !c.generate_symbols);
}

static void test_git(void)
{
	pass_gpd_config c;
	char error[256] = "";

	CHECK(load("[git]\nenabled = false\n", &c, error, sizeof(error)));
	CHECK(!c.git_enabled);
	CHECK(load("[git]\nenabled = true\n", &c, error, sizeof(error)));
	CHECK(c.git_enabled);
}

static void test_clipboard(void)
{
	pass_gpd_config c;
	char error[256] = "";

	CHECK(load("[clipboard]\ntimeout = 0\n", &c, error, sizeof(error)));
	CHECK(c.clipboard_timeout == 0);
	CHECK(load("[clipboard]\ntimeout = 86400\n", &c, error, sizeof(error)));
	CHECK(c.clipboard_timeout == 86400);
}

static void test_gpg(void)
{
	pass_gpd_config c;
	char error[256] = "";

	CHECK(load("[gpg]\npinentry = \"gpg\"\n", &c, error, sizeof(error)));
	CHECK(c.pinentry == PASS_GPD_GPG_PINENTRY_GPG);
	CHECK(
	    load("[gpg]\npinentry = \"internal\"\n", &c, error, sizeof(error)));
	CHECK(c.pinentry == PASS_GPD_GPG_PINENTRY_INTERNAL);
	CHECK(load("[gpg]\n", &c, error, sizeof(error)));
	CHECK(c.pinentry == PASS_GPD_GPG_PINENTRY_INTERNAL);
}

static void test_missing_file(void)
{
	pass_gpd_config c;
	char error[256] = "";

	unlink(path);
	CHECK(pass_gpd_config_load(&c, error, sizeof(error)));
	CHECK(c.path[0] == '\0');
	CHECK(pass_gpd_config_action(&c, 'q') == PASS_GPD_ACT_QUIT);
}

static void test_overrides(void)
{
	pass_gpd_config c;
	char error[256] = "";

	CHECK(load("[keybindings]\nquit = \"x\"\nhelp = []\n"
		   "[theme]\nbar = 17\naccent = \"#ff0000\"\n"
		   "background = \"bright_blue\"\nforeground = \"default\"\n",
		   &c, error, sizeof(error)));
	CHECK(strcmp(c.path, path) == 0);
	CHECK(pass_gpd_config_action(&c, 'x') == PASS_GPD_ACT_QUIT);
	CHECK(pass_gpd_config_action(&c, 'q') == PASS_GPD_ACT_COUNT);
	CHECK(pass_gpd_config_action(&c, KEY_F(1)) == PASS_GPD_ACT_COUNT);
	CHECK(strcmp(c.bindings[PASS_GPD_ACT_HELP].label, "Disabled") == 0);
	CHECK(c.palette.bar == 17);
	CHECK(c.palette.accent == 196);
	CHECK(c.background == 12);
	CHECK(c.foreground == -1);
}

static void test_errors(void)
{
	static const struct {
		const char *text, *message;
	} cases[] = {
	    {"[keybindings]\nfly = \"f\"\n", "fly: unknown action"},
	    {"[keybindings]\nquit = []\n", "quit: must have a shortcut"},
	    {"[keybindings]\nquit = \"Hyper+X\"\n", "quit: invalid shortcut"},
	    {"[keybindings]\nhelp = \"q\"\n",
	     "keybindings: conflict between help and quit"},
	    {"[keybindings]\nhelp = 1\n",
	     "expected a shortcut string or array"},
	    {"[keybindings]\nhelp = [\"a\", \"b\", \"c\", \"d\", \"e\"]\n",
	     "expected up to four distinct shortcut strings"},
	    {"[theme]\nbar = 256\n", "bar: expected -1..255"},
	    {"[theme]\nbar = \"#12345\"\n", "bar: expected -1..255"},
	    {"[theme]\nglow = 1\n", "glow: unknown theme color"},
	    {"[colours]\n", "colours: unknown configuration table"},
	    {"[gpg]\npinentry = \"curses\"\n",
	     "pinentry: expected \"internal\" or \"gpg\""},
	    {"[gpg]\npinentry = 1\n",
	     "pinentry: expected \"internal\" or \"gpg\""},
	    {"[gpg]\nagent = \"x\"\n", "agent: unknown gpg option"},
	    {"gpg = 1\n", "gpg: expected a table"},
	    {"[clipboard]\ntimeout = -1\n", "timeout: expected 0..86400"},
	    {"[clipboard]\ntimeout = 86401\n", "timeout: expected 0..86400"},
	    {"[clipboard]\ntimeout = \"45\"\n", "timeout: expected 0..86400"},
	    {"[clipboard]\ncommand = \"wl-copy\"\n",
	     "command: unknown clipboard option"},
	    {"[clipboard]\nclear = \"x\"\n", "clear: unknown clipboard option"},
	    {"[git]\nenabled = \"yes\"\n", "enabled: expected true or false"},
	    {"[git]\nsign = true\n", "sign: unknown git option"},
	    {"[generate]\nlength = 0\n", "length: expected 1..1024"},
	    {"[generate]\nlength = 1025\n", "length: expected 1..1024"},
	    {"[generate]\nsymbols = 1\n", "symbols: expected true or false"},
	    {"[share]\nttl = 0\n", "ttl: expected 1..3600"},
	    {"[share]\nttl = 3601\n", "ttl: expected 1..3600"},
	    {"[share]\naddress = \"localhost\"\n",
	     "address: expected \"\" or an IPv4 address"},
	    {"[share]\naddress = \"::1\"\n",
	     "address: expected \"\" or an IPv4 address"},
	    {"[share]\nport = 80\n", "port: unknown share option"},
	    {"[qr]\ngraphics = \"png\"\n",
	     "graphics: expected \"auto\", \"kitty\", \"sixel\" or "
	     "\"ascii\""},
	    {"[keybindings]\notp = \"c\"\n",
	     "keybindings: conflict between copy and otp"},
	    {"[keybindings]\nsave = \"a\"\n",
	     "keybindings: conflict between add and save"},
	    {"[keybindings]\ncopy = \"r\"\n",
	     "keybindings: conflict between reveal and copy"},
	    {"[keybindings]\nreveal = \"q\"\n",
	     "keybindings: conflict between quit and reveal"},
	    {"[keybindings\n", path},
	};

	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		pass_gpd_config c;
		char error[512] = "";
		bool ok = load(cases[i].text, &c, error, sizeof(error));
		CHECK(!ok);
		CHECK(strstr(error, cases[i].message) != NULL);
		if (ok || !strstr(error, cases[i].message))
			fprintf(stderr, "  case %zu: %s\n", i, error);
	}
}

static void test_dump_is_valid(void)
{
	pass_gpd_config c, defaults;
	char error[512] = "";
	FILE *f = fopen(path, "w");

	CHECK(f != NULL);
	if (!f)
		return;
	pass_gpd_config_dump(f);
	fclose(f);
	CHECK(pass_gpd_config_load(&c, error, sizeof(error)));
	pass_gpd_config_default(&defaults);
	CHECK(memcmp(c.bindings, defaults.bindings, sizeof(c.bindings)) == 0);
	CHECK(memcmp(&c.palette, &defaults.palette, sizeof(c.palette)) == 0);
	CHECK(c.pinentry == defaults.pinentry);
	CHECK(c.clipboard_timeout == defaults.clipboard_timeout);
	CHECK(c.git_enabled == defaults.git_enabled);
	CHECK(c.generate_length == defaults.generate_length);
	CHECK(c.generate_symbols == defaults.generate_symbols);
	CHECK(c.share_ttl == defaults.share_ttl);
	CHECK(c.qr_graphics == defaults.qr_graphics);
}

int main(void)
{
	if (!mkdtemp(home))
		return 1;
	snprintf(folder, sizeof(folder), "%s/pass-gpd", home);
	snprintf(path, sizeof(path), "%s/config.toml", folder);
	mkdir(folder, 0700);
	setenv("XDG_CONFIG_HOME", home, 1);
	test_key_names();
	test_defaults();
	test_missing_file();
	test_overrides();
	test_gpg();
	test_clipboard();
	test_git();
	test_generate();
	test_share();
	test_errors();
	test_dump_is_valid();
	unlink(path);
	rmdir(folder);
	rmdir(home);
	if (failures) {
		fprintf(stderr, "%d check(s) failed\n", failures);
		return 1;
	}
	puts("all tests passed");
	return 0;
}
