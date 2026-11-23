/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Chris <goabonga@pm.me> */

#include "browse.h"

#include <ctui/text.h>
#include <ctui/theme.h>
#include <stdlib.h>
#include <string.h>

enum { KEY_ESC = 27 };

static char lower(char c)
{
	return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c;
}

/* Whether the n bytes of word appear in name, ignoring the case. */
static bool contains(const char *name, const char *word, size_t n)
{
	for (; *name; name++) {
		size_t i = 0;
		while (i < n && name[i] && lower(name[i]) == lower(word[i]))
			i++;
		if (i == n)
			return true;
	}
	return n == 0;
}

bool pass_gpd_browse_match(const char *name, const char *filter)
{
	while (*filter) {
		while (*filter == ' ')
			filter++;
		size_t n = strcspn(filter, " ");
		if (n && !contains(name, filter, n))
			return false;
		filter += n;
	}
	return true;
}

static void release(pass_gpd_browse *b)
{
	free(b->items);
	free(b->index);
	b->items = NULL;
	b->index = NULL;
	b->count = 0;
}

/* Rebuilds the shown entries, keeping the selected one when it stays. */
static bool refilter(pass_gpd_browse *b)
{
	const char *keep = pass_gpd_browse_selected(b);
	size_t total = b->entries ? b->entries->count : 0, n = 0;
	ctui_list_item *items = NULL;
	size_t *index = NULL;

	if (total) {
		items = calloc(total, sizeof(*items));
		index = calloc(total, sizeof(*index));
		if (!items || !index) {
			free(items);
			free(index);
			return false;
		}
	}
	for (size_t i = 0; i < total; i++)
		if (pass_gpd_browse_match(b->entries->items[i], b->filter)) {
			items[n].text = b->entries->items[i];
			index[n++] = i;
		}
	release(b);
	b->items = items;
	b->index = index;
	b->count = n;
	ctui_list_init(&b->list, b->items, b->count, false);
	if (keep)
		pass_gpd_browse_select(b, keep);
	return true;
}

bool pass_gpd_browse_set(pass_gpd_browse *b, const pass_gpd_store_list *entries)
{
	/* The selection names an entry of the old list: forget it first. */
	b->count = 0;
	b->entries = entries;
	return refilter(b);
}

void pass_gpd_browse_free(pass_gpd_browse *b)
{
	release(b);
	b->entries = NULL;
}

const char *pass_gpd_browse_selected(const pass_gpd_browse *b)
{
	if (!b->count || b->list.selected >= b->count)
		return NULL;
	return b->items[b->list.selected].text;
}

bool pass_gpd_browse_select(pass_gpd_browse *b, const char *name)
{
	for (size_t i = 0; i < b->count; i++)
		if (!strcmp(b->items[i].text, name))
			return ctui_list_select(&b->list, i);
	return false;
}

void pass_gpd_browse_filter(pass_gpd_browse *b)
{
	ctui_input_init(&b->input, b->filter, sizeof(b->filter));
	b->filtering = true;
}

void pass_gpd_browse_clear(pass_gpd_browse *b)
{
	b->filter[0] = '\0';
	b->filtering = false;
	refilter(b);
}

void pass_gpd_browse_filter_key(pass_gpd_browse *b, int key)
{
	if (!b->filtering)
		return;
	if (key == KEY_UP || key == KEY_DOWN) {
		ctui_list_key(&b->list, key, 1);
		return;
	}
	switch (ctui_input_key(&b->input, key)) {
	case CTUI_INPUT_CHANGED:
		refilter(b);
		break;
	case CTUI_INPUT_SUBMITTED:
		b->filtering = false;
		break;
	case CTUI_INPUT_CANCELLED:
		pass_gpd_browse_clear(b);
		break;
	default:
		break;
	}
}

int pass_gpd_browse_rows(const pass_gpd_browse *b, int height)
{
	return b->filtering || b->filter[0] ? height - 1 : height;
}

bool pass_gpd_browse_key(pass_gpd_browse *b, int key, int rows)
{
	if (key == '\n' || key == ' ' || key == KEY_ENTER)
		return false; /* the open action decides */
	if (key == KEY_ESC && b->filter[0]) {
		pass_gpd_browse_clear(b);
		return true;
	}
	size_t page = rows > 1 ? (size_t)rows - 1 : 1;
	return ctui_list_key(&b->list, key, page) != CTUI_LIST_NONE;
}

bool pass_gpd_browse_mouse(pass_gpd_browse *b, int row, mmask_t bstate,
			   int rows)
{
	if (bstate & (BUTTON1_PRESSED | BUTTON1_CLICKED)) {
		int hit = ctui_list_hit(&b->list, rows, row);
		if (hit < 0)
			return false;
		if ((size_t)hit == b->list.selected)
			return true;
		ctui_list_select(&b->list, (size_t)hit);
	} else if (bstate & BUTTON4_PRESSED) {
		ctui_list_key(&b->list, KEY_UP, 1);
	} else if (bstate & BUTTON5_PRESSED) {
		ctui_list_key(&b->list, KEY_DOWN, 1);
	}
	return false;
}

void pass_gpd_browse_draw(pass_gpd_browse *b, int y, int x, int height,
			  int width)
{
	int rows = pass_gpd_browse_rows(b, height);

	if (rows > 0) {
		ctui_list_scroll(&b->list, rows);
		ctui_list_draw(&b->list, y, x, width, rows);
	}
	if (rows < height && width > 2) {
		int row = y + height - 1;
		ctui_put(row, x, 2, "/", ctui_attr(CTUI_PAIR_MUTED, false));
		if (!b->filtering)
			ctui_input_init(&b->input, b->filter,
					sizeof(b->filter));
		ctui_input_draw(&b->input, row, x + 2, width - 2, b->filtering);
	}
}
