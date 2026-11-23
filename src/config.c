/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Chris <goabonga@pm.me> */

#include "config.h"
#include "toml_bridge.h"

#include <arpa/inet.h>
#include <ctui/terminal.h>
#include <curses.h>
#include <errno.h>
#include <fcntl.h>
#include <json-c/json.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

typedef struct action_spec {
	const char *name, *defaults[PASS_GPD_BINDING_KEYS];
} action_spec;

static const action_spec actions[PASS_GPD_ACT_COUNT] = {
    [PASS_GPD_ACT_HELP] = {"help", {"F1", "?"}},
    [PASS_GPD_ACT_QUIT] = {"quit", {"q", "Ctrl+Q"}},
    [PASS_GPD_ACT_OPEN] = {"open", {"Enter"}},
    [PASS_GPD_ACT_FILTER] = {"filter", {"/"}},
    [PASS_GPD_ACT_REVEAL] = {"reveal", {"r"}},
    [PASS_GPD_ACT_COPY] = {"copy", {"c"}},
    [PASS_GPD_ACT_ADD] = {"add", {"a"}},
    [PASS_GPD_ACT_EDIT] = {"edit", {"e"}},
    [PASS_GPD_ACT_RENAME] = {"rename", {"m"}},
    [PASS_GPD_ACT_DELETE] = {"delete", {"d"}},
    [PASS_GPD_ACT_SAVE] = {"save", {"Ctrl+S"}},
    [PASS_GPD_ACT_OTP] = {"otp", {"o"}},
    [PASS_GPD_ACT_ADD_OTP] = {"add_otp", {"A"}},
    [PASS_GPD_ACT_SHARE] = {"share", {"s"}},
};

const char *pass_gpd_config_action_name(pass_gpd_action action)
{
	return action < PASS_GPD_ACT_COUNT ? actions[action].name : "";
}

/* The settings of the other tables: [gpg], ... */
typedef enum option_kind {
	OPTION_CHOICE,	 /* a string among choices, stored as its index */
	OPTION_UNSIGNED, /* an integer from min to max */
	OPTION_BOOL,	 /* true or false */
	OPTION_ADDRESS,	 /* "" or an IPv4 address, in a text of size bytes */
} option_kind;

typedef struct option_spec {
	const char *table, *name;
	option_kind kind;
	size_t offset;
	const char *const *choices; /* OPTION_CHOICE, NULL-terminated */
	const char *comment;	    /* for --dump-config */
	unsigned min, max;	    /* OPTION_UNSIGNED */
	size_t size;		    /* OPTION_ADDRESS, bytes with the NUL */
} option_spec;

static const char *const pinentry_choices[] = {"internal", "gpg", NULL};
/* In the order of pass_gpd_qr_graphics. */
static const char *const graphics_choices[] = {"auto", "kitty", "sixel",
					       "ascii", NULL};

#define TEXT_SIZE(field) sizeof(((pass_gpd_config *)0)->field)

static const option_spec options[] = {
    {.table = "gpg",
     .name = "pinentry",
     .kind = OPTION_CHOICE,
     .offset = offsetof(pass_gpd_config, pinentry),
     .choices = pinentry_choices,
     .comment = "\"internal\" asks the passphrase in pass-gpd, \"gpg\" uses "
		"the pinentry of gpg-agent"},
    {.table = "clipboard",
     .name = "timeout",
     .kind = OPTION_UNSIGNED,
     .offset = offsetof(pass_gpd_config, clipboard_timeout),
     .comment = "seconds before a copied secret is cleared, 0 = never",
     .max = 86400},
    {.table = "git",
     .name = "enabled",
     .kind = OPTION_BOOL,
     .offset = offsetof(pass_gpd_config, git_enabled),
     .comment = "record every change in the git repository of the store, "
		"offering to create it"},
    {.table = "generate",
     .name = "length",
     .kind = OPTION_UNSIGNED,
     .offset = offsetof(pass_gpd_config, generate_length),
     .comment = "characters of a generated password",
     .min = 1,
     .max = 1024},
    {.table = "generate",
     .name = "symbols",
     .kind = OPTION_BOOL,
     .offset = offsetof(pass_gpd_config, generate_symbols),
     .comment = "punctuation in generated passwords, not only letters "
		"and digits"},
    {.table = "share",
     .name = "ttl",
     .kind = OPTION_UNSIGNED,
     .offset = offsetof(pass_gpd_config, share_ttl),
     .comment = "seconds a shared secret waits for the phone",
     .min = 1,
     .max = 3600},
    {.table = "share",
     .name = "address",
     .kind = OPTION_ADDRESS,
     .offset = offsetof(pass_gpd_config, share_address),
     .comment = "IPv4 address to listen on; \"\" = the first network "
		"interface that is up",
     .size = TEXT_SIZE(share_address)},
    {.table = "qr",
     .name = "graphics",
     .kind = OPTION_CHOICE,
     .offset = offsetof(pass_gpd_config, qr_graphics),
     .choices = graphics_choices,
     .comment = "how QR codes are drawn: \"auto\", \"kitty\", \"sixel\" "
		"or \"ascii\""},
};

#define OPTION_COUNT (sizeof(options) / sizeof(options[0]))

static const char *const tables[] = {"keybindings", "theme", "gpg",
				     "clipboard",   "git",   "generate",
				     "share",	    "qr"};

static int normalize(int key)
{
	if (key == 127)
		return KEY_BACKSPACE;
	if (key == KEY_ENTER || key == '\r')
		return '\n';
	return key;
}

int pass_gpd_config_key(const char *name)
{
	size_t n = strlen(name);

	if (n == 6 && !strncasecmp(name, "Ctrl+", 5)) {
		unsigned char c = (unsigned char)name[5];
		if (c >= 'a' && c <= 'z')
			c = (unsigned char)(c - 'a' + 'A');
		if (c >= 'A' && c <= 'Z')
			return c - 'A' + 1;
	}
	if ((name[0] == 'F' || name[0] == 'f') && n >= 2) {
		char *end;
		long f = strtol(name + 1, &end, 10);
		if (!*end && f >= 1 && f <= 24)
			return KEY_F((int)f);
	}
	static const struct {
		const char *name;
		int code;
	} special[] = {
	    {"Backspace", KEY_BACKSPACE},
	    {"Delete", KEY_DC},
	    {"Enter", '\n'},
	    {"Tab", '\t'},
	    {"Space", ' '},
	    {"Left", KEY_LEFT},
	    {"Right", KEY_RIGHT},
	    {"Up", KEY_UP},
	    {"Down", KEY_DOWN},
	    {"Home", KEY_HOME},
	    {"End", KEY_END},
	    {"PageUp", KEY_PPAGE},
	    {"PageDown", KEY_NPAGE},
	};
	for (size_t i = 0; i < sizeof(special) / sizeof(special[0]); i++)
		if (!strcasecmp(name, special[i].name))
			return special[i].code;
	if (n == 1 && name[0] > 32 && name[0] <= 126)
		return (unsigned char)name[0];
	return -1;
}

static bool add_key(pass_gpd_binding *b, const char *name)
{
	int key = pass_gpd_config_key(name);
	size_t n = strlen(name), used = strlen(b->label);

	if (key < 0 || b->count == PASS_GPD_BINDING_KEYS ||
	    used + n + 4 >= sizeof(b->label))
		return false;
	key = normalize(key);
	for (size_t i = 0; i < b->count; i++)
		if (b->keys[i] == key)
			return false;
	if (used) {
		memcpy(b->label + used, " / ", 3);
		used += 3;
	}
	memcpy(b->label + used, name, n + 1);
	b->keys[b->count++] = key;
	return true;
}

void pass_gpd_config_default(pass_gpd_config *c)
{
	memset(c, 0, sizeof(*c));
	c->palette = ctui_palette_default();
	c->foreground = c->background = -1;
	c->clipboard_timeout = 45;
	c->git_enabled = true;
	c->generate_length = 25;
	c->generate_symbols = true;
	c->share_ttl = 60;
	c->qr_graphics = PASS_GPD_QR_AUTO;
	for (size_t i = 0; i < PASS_GPD_ACT_COUNT; i++)
		for (size_t j = 0;
		     j < PASS_GPD_BINDING_KEYS && actions[i].defaults[j]; j++)
			add_key(&c->bindings[i], actions[i].defaults[j]);
}

pass_gpd_action pass_gpd_config_action(const pass_gpd_config *c, int key)
{
	key = normalize(key);
	for (size_t a = 0; a < PASS_GPD_ACT_COUNT; a++)
		for (size_t i = 0; i < c->bindings[a].count; i++)
			if (c->bindings[a].keys[i] == key)
				return (pass_gpd_action)a;
	return PASS_GPD_ACT_COUNT;
}

static bool failure(char *error, size_t cap, const char *key,
		    const char *message)
{
	snprintf(error, cap, "%s: %s", key, message);
	return false;
}

static struct json_object *field(struct json_object *table, const char *name)
{
	struct json_object *value = NULL;

	if (table && json_object_is_type(table, json_type_object))
		json_object_object_get_ex(table, name, &value);
	return value;
}

static bool valid_string(struct json_object *value)
{
	return value && json_object_is_type(value, json_type_string) &&
	       strlen(json_object_get_string(value)) ==
		   (size_t)json_object_get_string_len(value);
}

static bool bindings(pass_gpd_config *c, struct json_object *table, char *error,
		     size_t cap)
{
	if (!table)
		return true;
	if (!json_object_is_type(table, json_type_object))
		return failure(error, cap, "keybindings", "expected a table");
	json_object_object_foreach(table, key, value)
	{
		int action = -1;
		for (int j = 0; j < PASS_GPD_ACT_COUNT; j++)
			if (!strcmp(key, actions[j].name)) {
				action = j;
				break;
			}
		if (action < 0)
			return failure(error, cap, key, "unknown action");
		pass_gpd_binding *b = &c->bindings[action];
		memset(b, 0, sizeof(*b));
		if (valid_string(value)) {
			if (!add_key(b, json_object_get_string(value)))
				return failure(error, cap, key,
					       "invalid shortcut");
		} else if (value &&
			   json_object_is_type(value, json_type_array)) {
			for (size_t j = 0; j < json_object_array_length(value);
			     j++) {
				struct json_object *entry =
				    json_object_array_get_idx(value, j);
				if (!valid_string(entry) ||
				    !add_key(b, json_object_get_string(entry)))
					return failure(
					    error, cap, key,
					    "expected up to four distinct "
					    "shortcut strings");
			}
		} else
			return failure(error, cap, key,
				       "expected a shortcut string or array");
		if (!b->count)
			snprintf(b->label, sizeof(b->label), "Disabled");
	}
	return true;
}

static bool validate_bindings(const pass_gpd_config *c, char *error, size_t cap)
{
	if (!c->bindings[PASS_GPD_ACT_QUIT].count)
		return failure(error, cap, "quit", "must have a shortcut");
	for (int a = 0; a < PASS_GPD_ACT_COUNT; a++)
		for (int b = a + 1; b < PASS_GPD_ACT_COUNT; b++)
			for (size_t i = 0; i < c->bindings[a].count; i++)
				for (size_t j = 0; j < c->bindings[b].count;
				     j++)
					if (c->bindings[a].keys[i] ==
					    c->bindings[b].keys[j]) {
						snprintf(error, cap,
							 "keybindings: "
							 "conflict between %s "
							 "and %s",
							 actions[a].name,
							 actions[b].name);
						return false;
					}
	return true;
}

typedef struct color_spec {
	const char *name;
	size_t offset;
} color_spec;

#define PALETTE_FIELD(name)                                                    \
	{#name,                                                                \
	 offsetof(pass_gpd_config, palette) + offsetof(ctui_palette, name)}

static const color_spec colors[] = {
    {"foreground", offsetof(pass_gpd_config, foreground)},
    {"background", offsetof(pass_gpd_config, background)},
    PALETTE_FIELD(bar),
    PALETTE_FIELD(dark),
    PALETTE_FIELD(soft),
    PALETTE_FIELD(inactive),
    PALETTE_FIELD(text),
    PALETTE_FIELD(green),
    PALETTE_FIELD(red),
    PALETTE_FIELD(yellow),
    PALETTE_FIELD(info),
    PALETTE_FIELD(green_bright),
    PALETTE_FIELD(yellow_bright),
    PALETTE_FIELD(red_bright),
    PALETTE_FIELD(accent),
    PALETTE_FIELD(cyan),
    PALETTE_FIELD(black),
};

static int hex_digit(char c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

static bool color_value(struct json_object *value, int *out)
{
	if (value && json_object_is_type(value, json_type_int)) {
		int64_t color = json_object_get_int64(value);
		if (color < -1 || color > 255)
			return false;
		*out = (int)color;
		return true;
	}
	if (!valid_string(value))
		return false;
	const char *s = json_object_get_string(value);
	if (!strcasecmp(s, "default")) {
		*out = -1;
		return true;
	}
	static const char *const names[] = {"black",	    "red",
					    "green",	    "yellow",
					    "blue",	    "magenta",
					    "cyan",	    "white",
					    "bright_black", "bright_red",
					    "bright_green", "bright_yellow",
					    "bright_blue",  "bright_magenta",
					    "bright_cyan",  "bright_white"};
	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++)
		if (!strcasecmp(s, names[i])) {
			*out = (int)i;
			return true;
		}
	if (strlen(s) == 7 && s[0] == '#') {
		unsigned rgb = 0;
		for (size_t i = 1; i < 7; i++) {
			int digit = hex_digit(s[i]);
			if (digit < 0)
				return false;
			rgb = (rgb << 4u) | (unsigned)digit;
		}
		*out = ctui_terminal_quantize_rgb((int)(rgb >> 16u),
						  (int)((rgb >> 8u) & 255u),
						  (int)(rgb & 255u));
		return true;
	}
	return false;
}

static bool theme(pass_gpd_config *c, struct json_object *table, char *error,
		  size_t cap)
{
	if (!table)
		return true;
	if (!json_object_is_type(table, json_type_object))
		return failure(error, cap, "theme", "expected a table");
	json_object_object_foreach(table, key, value)
	{
		bool found = false;
		for (size_t j = 0; j < sizeof(colors) / sizeof(colors[0]); j++)
			if (!strcmp(key, colors[j].name)) {
				int *out =
				    (int *)((char *)c + colors[j].offset);
				if (!color_value(value, out))
					return failure(error, cap, key,
						       "expected -1..255, a "
						       "color name or #RRGGBB");
				found = true;
				break;
			}
		if (!found)
			return failure(error, cap, key, "unknown theme color");
	}
	return true;
}

/* "expected \"a\" or \"b\"" for the choices of an option. */
static void expected_choices(const option_spec *o, char *out, size_t cap)
{
	size_t used = (size_t)snprintf(out, cap, "expected");

	for (size_t i = 0; o->choices[i] && used < cap; i++)
		used += (size_t)snprintf(
		    out + used, cap - used, "%s\"%s\"",
		    i == 0 ? " " : (o->choices[i + 1] ? ", " : " or "),
		    o->choices[i]);
}

static bool option_value(pass_gpd_config *c, const option_spec *o,
			 struct json_object *value, char *error, size_t cap)
{
	char message[160];

	switch (o->kind) {
	case OPTION_CHOICE:
		if (valid_string(value))
			for (size_t i = 0; o->choices[i]; i++)
				if (!strcmp(json_object_get_string(value),
					    o->choices[i])) {
					*(int *)((char *)c + o->offset) =
					    (int)i;
					return true;
				}
		expected_choices(o, message, sizeof(message));
		return failure(error, cap, o->name, message);
	case OPTION_UNSIGNED:
		if (value && json_object_is_type(value, json_type_int)) {
			int64_t n = json_object_get_int64(value);
			if (n >= o->min && n <= o->max) {
				*(unsigned *)((char *)c + o->offset) =
				    (unsigned)n;
				return true;
			}
		}
		snprintf(message, sizeof(message), "expected %u..%u", o->min,
			 o->max);
		return failure(error, cap, o->name, message);
	case OPTION_BOOL:
		if (value && json_object_is_type(value, json_type_boolean)) {
			*(bool *)((char *)c + o->offset) =
			    json_object_get_boolean(value);
			return true;
		}
		return failure(error, cap, o->name, "expected true or false");
	case OPTION_ADDRESS: {
		struct in_addr address;
		if (valid_string(value) &&
		    (size_t)json_object_get_string_len(value) < o->size &&
		    (!json_object_get_string_len(value) ||
		     inet_pton(AF_INET, json_object_get_string(value),
			       &address) == 1)) {
			memcpy((char *)c + o->offset,
			       json_object_get_string(value),
			       (size_t)json_object_get_string_len(value) + 1);
			return true;
		}
		return failure(error, cap, o->name,
			       "expected \"\" or an IPv4 address");
	}
	}
	return false;
}

/* The options of one table ([gpg], ...). */
static bool settings(pass_gpd_config *c, const char *table,
		     struct json_object *value, char *error, size_t cap)
{
	if (!value)
		return true;
	if (!json_object_is_type(value, json_type_object))
		return failure(error, cap, table, "expected a table");
	json_object_object_foreach(value, key, item)
	{
		const option_spec *o = NULL;
		for (size_t i = 0; i < OPTION_COUNT; i++)
			if (!strcmp(options[i].table, table) &&
			    !strcmp(options[i].name, key))
				o = &options[i];
		if (!o) {
			char message[128];
			snprintf(message, sizeof(message), "unknown %s option",
				 table);
			return failure(error, cap, key, message);
		}
		if (!option_value(c, o, item, error, cap))
			return false;
	}
	return true;
}

static void dump_option(FILE *out, const pass_gpd_config *c,
			const option_spec *o)
{
	const int *value = (const int *)((const char *)c + o->offset);

	fprintf(out, "# %s\n", o->comment);
	switch (o->kind) {
	case OPTION_CHOICE:
		fprintf(out, "%s = \"%s\"\n", o->name, o->choices[*value]);
		break;
	case OPTION_UNSIGNED:
		fprintf(out, "%s = %u\n", o->name, *(const unsigned *)value);
		break;
	case OPTION_ADDRESS:
		fprintf(out, "%s = \"%s\"\n", o->name, (const char *)value);
		break;
	case OPTION_BOOL:
		fprintf(out, "%s = %s\n", o->name,
			*(const bool *)value ? "true" : "false");
		break;
	}
}

static bool config_path(pass_gpd_config *c, char *error, size_t cap)
{
	const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
	int n;

	if (xdg && xdg[0] == '/')
		n = snprintf(c->path, sizeof(c->path),
			     "%s/pass-gpd/config.toml", xdg);
	else if (home && home[0] == '/')
		n = snprintf(c->path, sizeof(c->path),
			     "%s/.config/pass-gpd/config.toml", home);
	else
		return true;
	return n >= 0 && (size_t)n < sizeof(c->path)
		   ? true
		   : failure(error, cap, "config", "path is too long");
}

static char *read_file(pass_gpd_config *c, size_t *size, char *error,
		       size_t cap)
{
	int fd = open(c->path, O_RDONLY | O_NONBLOCK);
	if (fd < 0) {
		if (errno == ENOENT)
			c->path[0] = '\0';
		else
			failure(error, cap, c->path, strerror(errno));
		return NULL;
	}
	struct stat st;
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0 ||
	    st.st_size > 65536) {
		close(fd);
		failure(error, cap, c->path,
			"expected a regular config file up to 64 KiB");
		return NULL;
	}
	size_t used = 0;
	*size = (size_t)st.st_size;
	char *text = malloc(*size + 1);
	if (!text) {
		close(fd);
		failure(error, cap, "config", "out of memory");
		return NULL;
	}
	while (used < *size) {
		ssize_t n = read(fd, text + used, *size - used);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			break;
		used += (size_t)n;
	}
	close(fd);
	text[used] = '\0';
	if (used != *size || memchr(text, 0, *size)) {
		free(text);
		failure(error, cap, c->path, "cannot read the whole TOML file");
		return NULL;
	}
	return text;
}

bool pass_gpd_config_load(pass_gpd_config *c, char *error, size_t cap)
{
	pass_gpd_config_default(c);
	if (!config_path(c, error, cap))
		return false;
	if (!c->path[0])
		return true;
	size_t size = 0;
	error[0] = '\0';
	char *text = read_file(c, &size, error, cap);
	if (!text)
		return !error[0];
	char detail[256] = "";
	struct json_object *root =
	    pass_gpd_toml_parse(text, size, c->path, detail, sizeof(detail));
	free(text);
	if (!root)
		return failure(error, cap, c->path, detail);
	pass_gpd_config candidate = *c;
	bool ok = true;
	json_object_object_foreach(root, key, value)
	{
		(void)value;
		bool known = false;
		for (size_t i = 0; i < sizeof(tables) / sizeof(tables[0]); i++)
			known = known || !strcmp(key, tables[i]);
		if (!known) {
			ok = failure(detail, sizeof(detail), key,
				     "unknown configuration table");
			break;
		}
	}
	if (ok)
		ok = bindings(&candidate, field(root, "keybindings"), detail,
			      sizeof(detail));
	if (ok)
		ok = theme(&candidate, field(root, "theme"), detail,
			   sizeof(detail));
	for (size_t i = 2; ok && i < sizeof(tables) / sizeof(tables[0]); i++)
		ok = settings(&candidate, tables[i], field(root, tables[i]),
			      detail, sizeof(detail));
	if (ok)
		ok = validate_bindings(&candidate, detail, sizeof(detail));
	json_object_put(root);
	if (!ok)
		return failure(error, cap, c->path, detail);
	*c = candidate;
	return true;
}

void pass_gpd_config_apply(pass_gpd_config *c)
{
	ctui_theme_set_palette(&c->palette);
	ctui_theme_init();
	c->style.attr[CTUI_PAIR_BODY] =
	    ctui_attr_color(c->foreground, c->background);
	c->style.attr[CTUI_PAIR_HEADING] =
	    ctui_attr_color(c->foreground, c->background);
	c->style.attr[CTUI_PAIR_MUTED] =
	    ctui_attr_color(c->palette.inactive, c->background);
	c->style.attr[CTUI_PAIR_BORDER] =
	    ctui_attr_color(c->palette.soft, c->background);
	c->style.attr[CTUI_PAIR_BORDER_SELECTED] =
	    ctui_attr_color(c->palette.accent, c->background);
	c->style.attr[CTUI_PAIR_ERROR] =
	    ctui_attr_color(c->palette.red, c->background);
	c->style.attr[CTUI_PAIR_CURSOR] =
	    ctui_attr_color(c->palette.cyan, c->background);
	bkgd((chtype)' ' | (chtype)c->style.attr[CTUI_PAIR_BODY]);
}

void pass_gpd_config_dump(FILE *out)
{
	pass_gpd_config c;

	pass_gpd_config_default(&c);
	fputs("# pass-gpd configuration; unspecified values retain their "
	      "defaults.\n[keybindings]\n",
	      out);
	for (size_t i = 0; i < PASS_GPD_ACT_COUNT; i++) {
		fprintf(out, "%s = [", actions[i].name);
		for (size_t j = 0;
		     j < PASS_GPD_BINDING_KEYS && actions[i].defaults[j]; j++)
			fprintf(out, "%s\"%s\"", j ? ", " : "",
				actions[i].defaults[j]);
		fputs("]\n", out);
	}
	fputs("\n# xterm-256 indexes (-1 = terminal default), names or #RRGGBB "
	      "strings\n[theme]\n",
	      out);
	for (size_t i = 0; i < sizeof(colors) / sizeof(colors[0]); i++)
		fprintf(out, "%s = %d\n", colors[i].name,
			*(const int *)((const char *)&c + colors[i].offset));
	for (size_t t = 2; t < sizeof(tables) / sizeof(tables[0]); t++) {
		fprintf(out, "\n[%s]\n", tables[t]);
		for (size_t i = 0; i < OPTION_COUNT; i++)
			if (!strcmp(options[i].table, tables[t]))
				dump_option(out, &c, &options[i]);
	}
}
