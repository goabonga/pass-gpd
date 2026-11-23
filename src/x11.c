/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Chris <goabonga@pm.me> */

/*
 * The X11 clipboard: an unmapped window owns the CLIPBOARD selection and
 * answers the requests for its text until another client owns it.
 */

#include "clipboard.h"

#include <stdlib.h>
#include <string.h>
#include <xcb/xcb.h>

enum {
	ATOM_CLIPBOARD,
	ATOM_TARGETS,
	ATOM_UTF8_STRING,
	ATOM_TEXT,
	ATOM_MIME_UTF8,
	ATOM_MIME,
	ATOM_COUNT
};

static const char *const atom_names[ATOM_COUNT] = {
    "CLIPBOARD",  "TARGETS", "UTF8_STRING", "TEXT", "text/plain;charset=utf-8",
    "text/plain",
};

typedef struct x11 {
	xcb_connection_t *c;
	xcb_window_t window;
	xcb_atom_t atoms[ATOM_COUNT];
	bool lost;
	const char *text;
	size_t len;
} x11;

static void destroy(x11 *x)
{
	if (x->window)
		xcb_destroy_window(x->c, x->window);
	xcb_flush(x->c);
	xcb_disconnect(x->c);
	free(x);
}

static bool intern(x11 *x)
{
	xcb_intern_atom_cookie_t cookies[ATOM_COUNT];

	for (size_t i = 0; i < ATOM_COUNT; i++)
		cookies[i] = xcb_intern_atom(
		    x->c, 0, (uint16_t)strlen(atom_names[i]), atom_names[i]);
	bool ok = true;
	for (size_t i = 0; i < ATOM_COUNT; i++) {
		xcb_intern_atom_reply_t *r =
		    xcb_intern_atom_reply(x->c, cookies[i], NULL);
		ok = ok && r;
		x->atoms[i] = r ? r->atom : XCB_ATOM_NONE;
		free(r);
	}
	return ok;
}

/* Whether the window owns the clipboard. */
static bool owns(x11 *x)
{
	xcb_get_selection_owner_reply_t *r = xcb_get_selection_owner_reply(
	    x->c, xcb_get_selection_owner(x->c, x->atoms[ATOM_CLIPBOARD]),
	    NULL);
	bool mine = r && r->owner == x->window;

	free(r);
	return mine;
}

static void *take(const char *text, size_t len)
{
	x11 *x = calloc(1, sizeof(*x));
	int number = 0;

	if (!x)
		return NULL;
	x->text = text;
	x->len = len;
	x->c = xcb_connect(NULL, &number);
	if (xcb_connection_has_error(x->c) || !intern(x)) {
		destroy(x);
		return NULL;
	}
	const xcb_setup_t *setup = xcb_get_setup(x->c);
	xcb_screen_iterator_t screens = xcb_setup_roots_iterator(setup);
	for (int i = 0; i < number && screens.rem; i++)
		xcb_screen_next(&screens);
	if (!screens.rem) {
		destroy(x);
		return NULL;
	}
	x->window = xcb_generate_id(x->c);
	xcb_create_window(x->c, XCB_COPY_FROM_PARENT, x->window,
			  screens.data->root, 0, 0, 1, 1, 0,
			  XCB_WINDOW_CLASS_INPUT_ONLY,
			  screens.data->root_visual, 0, NULL);
	xcb_set_selection_owner(x->c, x->window, x->atoms[ATOM_CLIPBOARD],
				XCB_CURRENT_TIME);
	if (!owns(x)) {
		destroy(x);
		return NULL;
	}
	return x;
}

static bool is_text(const x11 *x, xcb_atom_t target)
{
	return target == XCB_ATOM_STRING ||
	       target == x->atoms[ATOM_UTF8_STRING] ||
	       target == x->atoms[ATOM_TEXT] ||
	       target == x->atoms[ATOM_MIME_UTF8] ||
	       target == x->atoms[ATOM_MIME];
}

static void answer(x11 *x, const xcb_selection_request_event_t *e)
{
	xcb_selection_notify_event_t notify = {0};
	xcb_atom_t property = e->property ? e->property : e->target;

	notify.response_type = XCB_SELECTION_NOTIFY;
	notify.time = e->time;
	notify.requestor = e->requestor;
	notify.selection = e->selection;
	notify.target = e->target;
	notify.property = XCB_ATOM_NONE; /* refused */
	if (e->selection == x->atoms[ATOM_CLIPBOARD] &&
	    e->target == x->atoms[ATOM_TARGETS]) {
		xcb_atom_t targets[] = {
		    x->atoms[ATOM_TARGETS],   x->atoms[ATOM_UTF8_STRING],
		    XCB_ATOM_STRING,	      x->atoms[ATOM_TEXT],
		    x->atoms[ATOM_MIME_UTF8], x->atoms[ATOM_MIME]};
		xcb_change_property(x->c, XCB_PROP_MODE_REPLACE, e->requestor,
				    property, XCB_ATOM_ATOM, 32,
				    sizeof(targets) / sizeof(targets[0]),
				    targets);
		notify.property = property;
	} else if (e->selection == x->atoms[ATOM_CLIPBOARD] &&
		   is_text(x, e->target)) {
		xcb_atom_t type = e->target == x->atoms[ATOM_TEXT]
				      ? x->atoms[ATOM_UTF8_STRING]
				      : e->target;
		xcb_change_property(x->c, XCB_PROP_MODE_REPLACE, e->requestor,
				    property, type, 8, (uint32_t)x->len,
				    x->text);
		notify.property = property;
	}
	xcb_send_event(x->c, 0, e->requestor, XCB_EVENT_MASK_NO_EVENT,
		       (const char *)&notify);
	xcb_flush(x->c);
}

static int fd(void *state)
{
	x11 *x = state;

	xcb_flush(x->c);
	return xcb_get_file_descriptor(x->c);
}

static bool dispatch(void *state)
{
	x11 *x = state;
	xcb_generic_event_t *e;

	while ((e = xcb_poll_for_event(x->c))) {
		uint8_t type = e->response_type & 0x7fU;
		if (type == XCB_SELECTION_REQUEST)
			answer(x, (xcb_selection_request_event_t *)e);
		else if (type == XCB_SELECTION_CLEAR)
			x->lost = true;
		free(e);
	}
	return !x->lost && !xcb_connection_has_error(x->c);
}

static void release(void *state, bool clear)
{
	x11 *x = state;

	/* Given up while it is still ours: the clipboard is then empty. */
	if (clear && !x->lost && owns(x))
		xcb_set_selection_owner(
		    x->c, XCB_NONE, x->atoms[ATOM_CLIPBOARD], XCB_CURRENT_TIME);
	destroy(x);
}

const pass_gpd_clipboard_backend pass_gpd_clipboard_x11 = {"x11", take, fd,
							   dispatch, release};
