/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Chris <goabonga@pm.me> */

#include "help.h"

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

static const pass_gpd_config *bound;
static pass_gpd_config defaults;
static ctui_help_entry general[4], list[12], entry[10], editor[2];
static const ctui_help_group groups[] = {
    {"General", general, COUNT(general)},
    {"Entries", list, COUNT(list)},
    {"Entry", entry, COUNT(entry)},
    {"Editor", editor, COUNT(editor)},
};

/* The bound configuration, or the defaults. */
static const pass_gpd_config *config(void)
{
	if (bound)
		return bound;
	if (!defaults.bindings[PASS_GPD_ACT_QUIT].count)
		pass_gpd_config_default(&defaults);
	return &defaults;
}

void pass_gpd_help_bind(const pass_gpd_config *c)
{
	bound = c;
}

void pass_gpd_help_open(pass_gpd_help *help)
{
	const pass_gpd_config *c = config();

	general[0] = (ctui_help_entry){c->bindings[PASS_GPD_ACT_HELP].label,
				       "Show the keyboard shortcuts"};
	general[1] = (ctui_help_entry){"Esc", "Close the shortcuts"};
	general[2] =
	    (ctui_help_entry){c->bindings[PASS_GPD_ACT_QUIT].label, "Quit"};
	general[3] = (ctui_help_entry){"y / n", "Answer a question"};
	list[0] = (ctui_help_entry){"Up / Down", "Select an entry"};
	list[1] = (ctui_help_entry){c->bindings[PASS_GPD_ACT_OPEN].label,
				    "Open the selected entry"};
	list[2] = (ctui_help_entry){c->bindings[PASS_GPD_ACT_FILTER].label,
				    "Filter the entries"};
	list[3] = (ctui_help_entry){"Esc", "Clear the filter"};
	list[4] = (ctui_help_entry){c->bindings[PASS_GPD_ACT_COPY].label,
				    "Copy the password of the selected entry"};
	list[5] = (ctui_help_entry){c->bindings[PASS_GPD_ACT_ADD].label,
				    "Add an entry"};
	list[6] = (ctui_help_entry){c->bindings[PASS_GPD_ACT_EDIT].label,
				    "Edit the selected entry"};
	list[7] = (ctui_help_entry){c->bindings[PASS_GPD_ACT_RENAME].label,
				    "Rename or move the selected entry"};
	list[8] = (ctui_help_entry){c->bindings[PASS_GPD_ACT_DELETE].label,
				    "Delete the selected entry"};
	list[9] = (ctui_help_entry){c->bindings[PASS_GPD_ACT_OTP].label,
				    "Copy the OTP code of the selected entry"};
	list[10] = (ctui_help_entry){c->bindings[PASS_GPD_ACT_ADD_OTP].label,
				     "Add an OTP entry, or an OTP secret to an "
				     "entry"};
	list[11] = (ctui_help_entry){c->bindings[PASS_GPD_ACT_SHARE].label,
				     "Share the selected entry with a phone"};
	entry[0] = (ctui_help_entry){c->bindings[PASS_GPD_ACT_REVEAL].label,
				     "Show or hide the password"};
	entry[1] = (ctui_help_entry){c->bindings[PASS_GPD_ACT_COPY].label,
				     "Copy the password"};
	entry[2] = (ctui_help_entry){c->bindings[PASS_GPD_ACT_EDIT].label,
				     "Edit the entry"};
	entry[3] = (ctui_help_entry){c->bindings[PASS_GPD_ACT_RENAME].label,
				     "Rename or move the entry"};
	entry[4] = (ctui_help_entry){c->bindings[PASS_GPD_ACT_DELETE].label,
				     "Delete the entry"};
	entry[5] = (ctui_help_entry){c->bindings[PASS_GPD_ACT_OTP].label,
				     "Copy the OTP code"};
	entry[6] = (ctui_help_entry){c->bindings[PASS_GPD_ACT_SHARE].label,
				     "Share the password or the OTP code"};
	entry[7] =
	    (ctui_help_entry){c->bindings[PASS_GPD_ACT_ADD_OTP].label,
			      "Add or replace the OTP secret of the entry"};
	entry[8] = (ctui_help_entry){"Up / Down", "Scroll the entry"};
	entry[9] = (ctui_help_entry){"Esc", "Back to the entries"};
	editor[0] = (ctui_help_entry){c->bindings[PASS_GPD_ACT_SAVE].label,
				      "Save the entry"};
	editor[1] = (ctui_help_entry){"Esc", "Cancel the changes"};
	ctui_helpview_init(&help->view, groups, COUNT(groups));
	help->view.title = "Keyboard shortcuts";
	help->open = true;
}

void pass_gpd_help_key(pass_gpd_help *help, int key, int lines, int cols)
{
	if (!help->open)
		return;
	if (pass_gpd_config_action(config(), key) == PASS_GPD_ACT_HELP ||
	    ctui_helpview_key(&help->view, key, lines, cols) !=
		CTUI_DIALOG_OPEN)
		help->open = false;
}

void pass_gpd_help_mouse(pass_gpd_help *help, int y, int x, mmask_t bstate,
			 int lines, int cols)
{
	if (!help->open)
		return;
	if (bstate & (BUTTON1_PRESSED | BUTTON1_CLICKED)) {
		if (ctui_helpview_click(&help->view, lines, cols, y, x) !=
		    CTUI_DIALOG_OPEN)
			help->open = false;
	} else if (bstate & BUTTON4_PRESSED) {
		ctui_helpview_wheel(&help->view, lines, cols, -1);
	} else if (bstate & BUTTON5_PRESSED) {
		ctui_helpview_wheel(&help->view, lines, cols, 1);
	}
}

void pass_gpd_help_draw(const pass_gpd_help *help)
{
	if (help->open)
		ctui_helpview_draw(&help->view);
}
