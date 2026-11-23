/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Chris <goabonga@pm.me> */

/*
 * The Wayland clipboard, held through a data-control protocol: the
 * standard ext-data-control-v1, else wlr-data-control-unstable-v1. Both
 * have the same requests and events, so one code drives either through
 * the interfaces of the protocol found.
 */

#include "clipboard.h"

#include "ext-data-control-v1-client-protocol.h"
#include "wlr-data-control-unstable-v1-client-protocol.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <wayland-client.h>

/* The requests and events, numbered alike in both protocols. */
enum {
	MANAGER_CREATE_DATA_SOURCE = 0,
	MANAGER_GET_DATA_DEVICE = 1,
	MANAGER_DESTROY = 2,
	DEVICE_SET_SELECTION = 0,
	DEVICE_DESTROY = 1,
	SOURCE_OFFER = 0,
	SOURCE_DESTROY = 1,
	OFFER_DESTROY = 1,
};

typedef struct protocol {
	const struct wl_interface *manager, *device, *source;
} protocol;

static const protocol ext = {&ext_data_control_manager_v1_interface,
			     &ext_data_control_device_v1_interface,
			     &ext_data_control_source_v1_interface};
static const protocol wlr = {&zwlr_data_control_manager_v1_interface,
			     &zwlr_data_control_device_v1_interface,
			     &zwlr_data_control_source_v1_interface};

static const char *const mime_types[] = {
    "text/plain;charset=utf-8", "UTF8_STRING", "TEXT", "STRING", "text/plain",
};

typedef struct wayland {
	struct wl_display *display;
	struct wl_registry *registry;
	struct wl_seat *seat;
	struct wl_proxy *manager, *device, *source;
	const protocol *protocol;
	uint32_t manager_version;
	bool lost;
	const char *text;
	size_t len;
} wayland;

static void global(void *data, struct wl_registry *registry, uint32_t name,
		   const char *interface, uint32_t version)
{
	wayland *w = data;

	if (!strcmp(interface, wl_seat_interface.name) && !w->seat) {
		w->seat =
		    wl_registry_bind(registry, name, &wl_seat_interface, 1);
	} else if (!strcmp(interface, ext.manager->name)) {
		if (w->manager) /* the standard one replaces the wlr one */
			wl_proxy_destroy(w->manager);
		w->protocol = &ext;
		w->manager_version = 1;
		w->manager = wl_registry_bind(registry, name, ext.manager, 1);
	} else if (!strcmp(interface, wlr.manager->name) && !w->manager) {
		w->protocol = &wlr;
		w->manager_version = version < 2 ? version : 2;
		w->manager = wl_registry_bind(registry, name, wlr.manager,
					      w->manager_version);
	}
}

static void global_remove(void *data, struct wl_registry *registry,
			  uint32_t name)
{
	(void)data;
	(void)registry;
	(void)name;
}

static const struct wl_registry_listener registry_listener = {global,
							      global_remove};

/* The events of the source: a client pastes, or the source is gone. */
typedef struct source_listener {
	void (*send)(void *data, struct wl_proxy *source, const char *mime,
		     int32_t fd);
	void (*cancelled)(void *data, struct wl_proxy *source);
} source_listener;

static void send_text(void *data, struct wl_proxy *source, const char *mime,
		      int32_t fd)
{
	wayland *w = data;
	size_t sent = 0;

	(void)source;
	(void)mime;
	while (sent < w->len) {
		ssize_t n = write(fd, w->text + sent, w->len - sent);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			break;
		sent += (size_t)n;
	}
	close(fd);
}

static void cancelled(void *data, struct wl_proxy *source)
{
	(void)source;
	((wayland *)data)->lost = true;
}

static const source_listener source_events = {send_text, cancelled};

/* The events of the device: the offers of other clients are dropped. */
typedef struct device_listener {
	void (*data_offer)(void *data, struct wl_proxy *device,
			   struct wl_proxy *offer);
	void (*selection)(void *data, struct wl_proxy *device,
			  struct wl_proxy *offer);
	void (*finished)(void *data, struct wl_proxy *device);
	void (*primary_selection)(void *data, struct wl_proxy *device,
				  struct wl_proxy *offer);
} device_listener;

static void data_offer(void *data, struct wl_proxy *device,
		       struct wl_proxy *offer)
{
	(void)data;
	(void)device;
	if (offer)
		wl_proxy_marshal_flags(offer, OFFER_DESTROY, NULL,
				       wl_proxy_get_version(offer),
				       WL_MARSHAL_FLAG_DESTROY);
}

static void selection(void *data, struct wl_proxy *device,
		      struct wl_proxy *offer)
{
	(void)data;
	(void)device;
	(void)offer; /* destroyed with its data_offer event */
}

static void finished(void *data, struct wl_proxy *device)
{
	(void)device;
	((wayland *)data)->lost = true;
}

static const device_listener device_events = {data_offer, selection, finished,
					      selection};

static void destroy(wayland *w)
{
	if (w->source)
		wl_proxy_marshal_flags(w->source, SOURCE_DESTROY, NULL,
				       wl_proxy_get_version(w->source),
				       WL_MARSHAL_FLAG_DESTROY);
	if (w->device)
		wl_proxy_marshal_flags(w->device, DEVICE_DESTROY, NULL,
				       wl_proxy_get_version(w->device),
				       WL_MARSHAL_FLAG_DESTROY);
	if (w->manager)
		wl_proxy_marshal_flags(w->manager, MANAGER_DESTROY, NULL,
				       wl_proxy_get_version(w->manager),
				       WL_MARSHAL_FLAG_DESTROY);
	if (w->seat)
		wl_seat_destroy(w->seat);
	if (w->registry)
		wl_registry_destroy(w->registry);
	if (w->display) {
		wl_display_roundtrip(w->display);
		wl_display_disconnect(w->display);
	}
	free(w);
}

static void *take(const char *text, size_t len)
{
	wayland *w = calloc(1, sizeof(*w));

	if (!w)
		return NULL;
	w->text = text;
	w->len = len;
	w->display = wl_display_connect(NULL);
	if (!w->display) {
		free(w);
		return NULL;
	}
	w->registry = wl_display_get_registry(w->display);
	wl_registry_add_listener(w->registry, &registry_listener, w);
	if (wl_display_roundtrip(w->display) < 0 || !w->seat || !w->manager) {
		destroy(w); /* no data-control protocol: nothing to do */
		return NULL;
	}
	const protocol *p = w->protocol;
	w->source =
	    wl_proxy_marshal_flags(w->manager, MANAGER_CREATE_DATA_SOURCE,
				   p->source, w->manager_version, 0, NULL);
	w->device = wl_proxy_marshal_flags(w->manager, MANAGER_GET_DATA_DEVICE,
					   p->device, w->manager_version, 0,
					   NULL, w->seat);
	if (!w->source || !w->device) {
		destroy(w);
		return NULL;
	}
	wl_proxy_add_listener(w->source, (void (**)(void))&source_events, w);
	wl_proxy_add_listener(w->device, (void (**)(void))&device_events, w);
	for (size_t i = 0; i < sizeof(mime_types) / sizeof(mime_types[0]); i++)
		wl_proxy_marshal_flags(w->source, SOURCE_OFFER, NULL,
				       wl_proxy_get_version(w->source), 0,
				       mime_types[i]);
	wl_proxy_marshal_flags(w->device, DEVICE_SET_SELECTION, NULL,
			       wl_proxy_get_version(w->device), 0, w->source);
	if (wl_display_roundtrip(w->display) < 0 || w->lost) {
		destroy(w);
		return NULL;
	}
	return w;
}

static int fd(void *state)
{
	wayland *w = state;

	wl_display_flush(w->display);
	return wl_display_get_fd(w->display);
}

static bool dispatch(void *state)
{
	wayland *w = state;

	if (wl_display_dispatch(w->display) < 0)
		return false;
	wl_display_flush(w->display);
	return !w->lost;
}

static void release(void *state, bool clear)
{
	wayland *w = state;

	/* Unset while it is still ours: the clipboard is then empty. */
	if (clear && !w->lost)
		wl_proxy_marshal_flags(w->device, DEVICE_SET_SELECTION, NULL,
				       wl_proxy_get_version(w->device), 0,
				       NULL);
	destroy(w);
}

const pass_gpd_clipboard_backend pass_gpd_clipboard_wayland = {
    "wayland", take, fd, dispatch, release};
