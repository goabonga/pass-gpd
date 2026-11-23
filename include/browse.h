/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Chris <goabonga@pm.me> */

#ifndef PASS_GPD_BROWSE_H
#define PASS_GPD_BROWSE_H

#include "store.h"

#include <ctui/input.h>
#include <ctui/list.h>
#include <curses.h>
#include <stdbool.h>
#include <stddef.h>

#define PASS_GPD_FILTER_MAX 256

/*
 * The list of the store entries and its incremental filter. The entries
 * stay with the caller; the list shows those matching the filter.
 */
typedef struct pass_gpd_browse {
	const pass_gpd_store_list *entries;
	ctui_list_item *items; /* the entries matching the filter */
	size_t *index;	       /* their index in entries */
	size_t count;
	ctui_list list;
	char filter[PASS_GPD_FILTER_MAX];
	ctui_input input;
	bool filtering; /* the filter has the keyboard */
} pass_gpd_browse;

/*
 * Whether name matches filter: every word of filter (separated by spaces)
 * appears in name, ignoring the case of ASCII letters. An empty filter
 * matches every name.
 */
bool pass_gpd_browse_match(const char *name, const char *filter);

/* Shows entries (NULL: none) through the current filter; false when out of
 * memory. */
bool pass_gpd_browse_set(pass_gpd_browse *b,
			 const pass_gpd_store_list *entries);
void pass_gpd_browse_free(pass_gpd_browse *b);

/* The selected entry, or NULL when the list is empty. */
const char *pass_gpd_browse_selected(const pass_gpd_browse *b);

/* Selects the entry name when it is shown. */
bool pass_gpd_browse_select(pass_gpd_browse *b, const char *name);

/* Gives the keyboard to the filter. */
void pass_gpd_browse_filter(pass_gpd_browse *b);

/* Feeds a key to the filter while it has the keyboard: the list follows
 * each change, Up and Down move in it, Enter keeps the filter and Esc
 * clears it; both give the keyboard back to the list. */
void pass_gpd_browse_filter_key(pass_gpd_browse *b, int key);

/* Clears the filter. */
void pass_gpd_browse_clear(pass_gpd_browse *b);

/* Feeds a key to the list; true when it was used. rows is the height of
 * the list. */
bool pass_gpd_browse_key(pass_gpd_browse *b, int key, int rows);

/*
 * A mouse event at row (relative to the top of the list, rows high): a
 * left press selects the entry under it and returns true when it was
 * already selected (the caller opens it), the wheel scrolls.
 */
bool pass_gpd_browse_mouse(pass_gpd_browse *b, int row, mmask_t bstate,
			   int rows);

/* Draws the list in height x width cells at (y, x), and the filter on its
 * last row while it is set or has the keyboard. */
void pass_gpd_browse_draw(pass_gpd_browse *b, int y, int x, int height,
			  int width);

/* Rows of the list itself in an area of height rows. */
int pass_gpd_browse_rows(const pass_gpd_browse *b, int height);

#endif /* PASS_GPD_BROWSE_H */
