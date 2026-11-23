/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Chris <goabonga@pm.me> */

#ifndef PASS_GPD_CONFIG_H
#define PASS_GPD_CONFIG_H

#include "gpg.h"
#include "qr.h"

#include <ctui/theme.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

#define PASS_GPD_BINDING_KEYS 4

typedef enum pass_gpd_action {
	PASS_GPD_ACT_HELP,
	PASS_GPD_ACT_QUIT,
	PASS_GPD_ACT_OPEN,
	PASS_GPD_ACT_FILTER,
	PASS_GPD_ACT_REVEAL,
	PASS_GPD_ACT_COPY,
	PASS_GPD_ACT_ADD,
	PASS_GPD_ACT_EDIT,
	PASS_GPD_ACT_RENAME,
	PASS_GPD_ACT_DELETE,
	PASS_GPD_ACT_SAVE,
	PASS_GPD_ACT_OTP,
	PASS_GPD_ACT_ADD_OTP,
	PASS_GPD_ACT_SHARE,
	PASS_GPD_ACT_COUNT
} pass_gpd_action;

typedef struct pass_gpd_binding {
	int keys[PASS_GPD_BINDING_KEYS];
	size_t count;
	char label[128]; /* "F1 / ?", or "Disabled" */
} pass_gpd_binding;

typedef struct pass_gpd_config {
	pass_gpd_binding bindings[PASS_GPD_ACT_COUNT];
	ctui_palette palette;
	ctui_style style;
	int foreground, background;
	pass_gpd_gpg_pinentry pinentry;	  /* [gpg] pinentry */
	unsigned clipboard_timeout;	  /* [clipboard] timeout, seconds */
	bool git_enabled;		  /* [git] enabled */
	unsigned generate_length;	  /* [generate] length */
	bool generate_symbols;		  /* [generate] symbols */
	unsigned share_ttl;		  /* [share] ttl, seconds */
	char share_address[64];		  /* [share] address, "" = chosen */
	pass_gpd_qr_graphics qr_graphics; /* [qr] graphics */
	char path[4096]; /* the file that was read, empty for the defaults */
} pass_gpd_config;

void pass_gpd_config_default(pass_gpd_config *config);

/*
 * The defaults, overridden by $XDG_CONFIG_HOME/pass-gpd/config.toml (or
 * ~/.config/pass-gpd/config.toml) when it exists. False with a message in
 * error when the file cannot be read or is invalid.
 */
bool pass_gpd_config_load(pass_gpd_config *config, char *error, size_t cap);

/* The name of an action in [keybindings] ("help"). */
const char *pass_gpd_config_action_name(pass_gpd_action action);

/* The action bound to key, or PASS_GPD_ACT_COUNT. */
pass_gpd_action pass_gpd_config_action(const pass_gpd_config *config, int key);

/* The key code of a shortcut name ("Ctrl+Q", "F1", "PageUp", "q"), or -1. */
int pass_gpd_config_key(const char *name);

/* Installs the palette and the colours; call after newterm(). */
void pass_gpd_config_apply(pass_gpd_config *config);

/* Writes the default configuration as TOML. */
void pass_gpd_config_dump(FILE *out);

#endif /* PASS_GPD_CONFIG_H */
