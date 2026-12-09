/* Small xdg-shell client used by the headless compositor integration test. */
#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include <wayland-client.h>
#include <wayland-client-protocol.h>

#include "xdg-shell-client-protocol.h"
#include "klest-workspace-v1-client-protocol.h"
#include "wlr-screencopy-unstable-v1-client-protocol.h"
#include "xwayland-test-virtual-keyboard-client-protocol.h"
#include "wlr-virtual-pointer-unstable-v1-client-protocol.h"
#include "../src/wayland/shm.h"

#include <linux/input-event-codes.h>

#include <xkbcommon/xkbcommon.h>

/* NOSONAR: the integration client intentionally keeps all Wayland handles and
 * observed protocol state together for one lifecycle test. */
struct test_client { // NOSONAR: aggregates Wayland handles and observed state.
	struct wl_display *display;
	struct wl_registry *registry;
	struct wl_compositor *compositor;
	struct wl_shm *shm;
	struct wl_output *output;
	struct wl_seat *seat;
	struct zwp_virtual_keyboard_manager_v1 *virtual_keyboard_manager;
	struct zwp_virtual_keyboard_v1 *virtual_keyboard;
	struct zwlr_virtual_pointer_manager_v1 *virtual_pointer_manager;
	struct zwlr_virtual_pointer_v1 *virtual_pointer;
	struct zwlr_screencopy_manager_v1 *screencopy;
	struct xdg_wm_base *wm_base;
	struct klest_workspace_manager_v1 *workspace_manager;
	struct wl_surface *surface;
	struct xdg_surface *xdg_surface;
	struct xdg_toplevel *toplevel;
	struct wl_buffer *buffer;
	uint32_t workspace_count;
	uint32_t active_workspace;
	uint32_t window_id;
	uint32_t own_window_id;    /* id of our xdg toplevel */
	uint32_t x11_window_id;    /* id of the X11 toplevel (XWayland test) */
	uint32_t x11_dialog_id;    /* id of the X11 transient dialog */
	uint32_t closed_id;        /* id from the latest window_closed event */
	uint32_t seen_ids[8];     /* distinct toplevel ids reported by the protocol */
	size_t seen_count;
	bool window_seen;
	bool window_title_seen;
	bool x11_initial_seen;   /* X11 window announced with its initial title */
	bool x11_window_seen;
	bool x11_dialog_seen;     /* X11 transient dialog became a toplevel */
	bool x11_active;          /* active flag of the latest X11 window event */
	bool x11_minimized;       /* minimized flag of the latest X11 window event */
	bool x11_maximized;       /* maximized flag of the latest X11 window event */
	bool window_closed;
	bool window_active;
	bool window_minimized;
	bool window_maximized;
	bool toplevel_activated;
	bool configured;
	bool popup_configured;
};

static void wm_base_ping(void *data, struct xdg_wm_base *wm_base,
	uint32_t serial)
{
	(void)data;
	xdg_wm_base_pong(wm_base, serial);
}

static const struct xdg_wm_base_listener wm_base_listener = {
	.ping = wm_base_ping,
};

static void surface_configure(void *data, struct xdg_surface *xdg_surface,
	uint32_t serial)
{
	struct test_client *client = data;
	xdg_surface_ack_configure(xdg_surface, serial);
	client->configured = true;
}

static const struct xdg_surface_listener xdg_surface_listener = {
	.configure = surface_configure,
};

static void toplevel_configure(void *data,
	struct xdg_toplevel *toplevel, // NOSONAR: protocol callback ABI requires this type.
	int32_t width, int32_t height,
	struct wl_array *states) // NOSONAR: protocol callback ABI requires this type.
{
	struct test_client *client = data;
	(void)toplevel;
	(void)width;
	(void)height;
	/* Track the activated state: in the keyboard-less headless test it is the
	 * observable proof that switching workspaces reactivates the window. */
	client->toplevel_activated = false;
	const uint32_t *state;
	wl_array_for_each(state, states) {
		if (*state == XDG_TOPLEVEL_STATE_ACTIVATED) {
			client->toplevel_activated = true;
		}
	}
}

static void toplevel_close(void *data,
	struct xdg_toplevel *toplevel) // NOSONAR: protocol callback ABI requires this type.
{
	(void)data;
	(void)toplevel;
}

static const struct xdg_toplevel_listener toplevel_listener = {
	.configure = toplevel_configure,
	.close = toplevel_close,
};

static void popup_surface_configure(void *data,
	struct xdg_surface *xdg_surface, uint32_t serial)
{
	struct test_client *client = data;
	xdg_surface_ack_configure(xdg_surface, serial);
	client->popup_configured = true;
}

static const struct xdg_surface_listener popup_surface_listener = {
	.configure = popup_surface_configure,
};

static void popup_handle_configure(void *data,
	struct xdg_popup *popup, // NOSONAR: protocol callback ABI requires this type.
	int32_t x, int32_t y, int32_t width, int32_t height)
{
	(void)data;
	(void)popup;
	(void)x;
	(void)y;
	(void)width;
	(void)height;
}

static void popup_handle_done(void *data,
	struct xdg_popup *popup) // NOSONAR: protocol callback ABI requires this type.
{
	(void)data;
	(void)popup;
}

static const struct xdg_popup_listener popup_listener = {
	.configure = popup_handle_configure,
	.popup_done = popup_handle_done,
};

static void workspace_state(void *data,
	struct klest_workspace_manager_v1 *manager, // NOSONAR: protocol callback ABI requires this type.
	uint32_t count, uint32_t active)
{
	struct test_client *client = data;
	(void)manager;
	client->workspace_count = count;
	client->active_workspace = active;
}

static void workspace_window(void *data, // NOSONAR: protocol callback ABI requires this arity.
	struct klest_workspace_manager_v1 *manager, // NOSONAR: protocol callback ABI requires this type.
	uint32_t id, uint32_t workspace, const char *title, uint32_t active,
	uint32_t minimized, uint32_t maximized)
{
	struct test_client *client = data;
	(void)manager;
	(void)workspace;
	if (title != NULL && strcmp(title, "Klest integration test") == 0) {
		client->window_title_seen = true;
		client->own_window_id = id;
	}
	if (title != NULL && strcmp(title, "Klest X11 integration test") == 0) {
		client->x11_initial_seen = true;
	}
	if (title != NULL && strcmp(title,
			"Klest X11 configured integration test") == 0) {
		client->x11_window_seen = true;
	}
	if (title != NULL && (client->x11_initial_seen || client->x11_window_seen) &&
			(client->x11_window_id == 0 || client->x11_window_id == id)) {
		/* Both titles belong to the same X11 window; keep tracking its
		 * state through the rename. */
		client->x11_window_id = id;
		client->x11_active = active != 0;
		client->x11_minimized = minimized != 0;
		client->x11_maximized = maximized != 0;
	}
	if (title != NULL && strcmp(title, "Klest X11 transient dialog") == 0) {
		client->x11_dialog_seen = true;
		client->x11_dialog_id = id;
	}
	/* Track distinct ids: the XWayland test asserts no extra toplevel
	 * (e.g. an override-redirect surface) ever shows up. */
	bool known = false;
	for (size_t i = 0; i < client->seen_count; i++) {
		if (client->seen_ids[i] == id) {
			known = true;
			break;
		}
	}
	if (!known && client->seen_count <
			sizeof(client->seen_ids) / sizeof(client->seen_ids[0])) {
		client->seen_ids[client->seen_count++] = id;
	}
	client->window_seen = true;
	client->window_id = id;
	client->window_active = active != 0;
	client->window_minimized = minimized != 0;
	client->window_maximized = maximized != 0;
}

static void workspace_window_closed(void *data,
	struct klest_workspace_manager_v1 *manager, // NOSONAR: protocol callback ABI requires this type.
	uint32_t id)
{
	struct test_client *client = data;
	(void)manager;
	client->closed_id = id;
	client->window_closed = true;
}

static const struct klest_workspace_manager_v1_listener workspace_listener = {
	.state = workspace_state,
	.window = workspace_window,
	.window_closed = workspace_window_closed,
};

static uint32_t min_version(uint32_t advertised, uint32_t supported)
{
	return advertised < supported ? advertised : supported;
}

/* ------------------------------------------------------------------ */
/* Screencopy: capture the actual scene and check the mapped window's pixel
 * is in the frame — what the user sees is what the capture contains. */

struct screencopy_state {
	struct wl_shm *shm;
	struct zwlr_screencopy_frame_v1 *frame;
	uint32_t format;
	uint32_t width;
	uint32_t height;
	uint32_t stride;
	struct wl_buffer *buffer;
	void *pixels;
	int fd;
	bool ready;
	bool failed;
};

static void frame_handle_buffer(void *data,
	struct zwlr_screencopy_frame_v1 *frame, // NOSONAR: protocol callback ABI.
	uint32_t format, uint32_t width, uint32_t height, uint32_t stride)
{
	struct screencopy_state *state = data;
	(void)frame;
	state->format = format;
	state->width = width;
	state->height = height;
	state->stride = stride;
}

static void frame_handle_flags(void *data,
	struct zwlr_screencopy_frame_v1 *frame, // NOSONAR: protocol callback ABI.
	uint32_t flags)
{
	(void)data;
	(void)frame;
	(void)flags;
}

static void frame_handle_ready(void *data,
	struct zwlr_screencopy_frame_v1 *frame, // NOSONAR: protocol callback ABI.
	uint32_t tv_sec_hi, uint32_t tv_sec_lo, uint32_t tv_usec)
{
	struct screencopy_state *state = data;
	(void)frame;
	(void)tv_sec_hi;
	(void)tv_sec_lo;
	(void)tv_usec;
	state->ready = true;
}

static void frame_handle_failed(void *data,
	struct zwlr_screencopy_frame_v1 *frame) // NOSONAR: protocol callback ABI.
{
	struct screencopy_state *state = data;
	(void)frame;
	state->failed = true;
}

static void frame_handle_damage(void *data,
	struct zwlr_screencopy_frame_v1 *frame, // NOSONAR: protocol callback ABI.
	uint32_t x, uint32_t y, uint32_t width, uint32_t height)
{
	(void)data;
	(void)frame;
	(void)x;
	(void)y;
	(void)width;
	(void)height;
}

static void frame_handle_linux_dmabuf(void *data,
	struct zwlr_screencopy_frame_v1 *frame, // NOSONAR: protocol callback ABI.
	uint32_t format, uint32_t width, uint32_t height)
{
	(void)data;
	(void)frame;
	(void)format;
	(void)width;
	(void)height;
}

static void frame_handle_buffer_done(void *data,
	struct zwlr_screencopy_frame_v1 *frame) // NOSONAR: protocol callback ABI.
{
	(void)data;
	(void)frame;
}

static const struct zwlr_screencopy_frame_v1_listener frame_listener = {
	.buffer = frame_handle_buffer,
	.flags = frame_handle_flags,
	.ready = frame_handle_ready,
	.failed = frame_handle_failed,
	.damage = frame_handle_damage,
	.linux_dmabuf = frame_handle_linux_dmabuf,
	.buffer_done = frame_handle_buffer_done,
};

/* Creates an SHM buffer in the format the compositor asked for (its size,
 * stride and format come from the `buffer` event). */
static bool make_shm_buffer(struct screencopy_state *state)
{
	size_t size = (size_t)state->stride * state->height;
	const char *runtime_dir = getenv("XDG_RUNTIME_DIR");
	if (runtime_dir == NULL || runtime_dir[0] == '\0') {
		return false;
	}
	char path[4096];
	int n = snprintf(path, sizeof(path), "%s/klest-sc-XXXXXX", runtime_dir);
	if (n < 0 || (size_t)n >= sizeof(path)) {
		return false;
	}
	state->fd = mkstemp(path);
	if (state->fd < 0) {
		return false;
	}
	(void)unlink(path);
	if (ftruncate(state->fd, (off_t)size) != 0) {
		return false;
	}
	state->pixels = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED,
		state->fd, 0);
	if (state->pixels == MAP_FAILED) {
		return false;
	}
	struct wl_shm_pool *pool = wl_shm_create_pool(state->shm, state->fd,
		(int32_t)size);
	if (pool == NULL) {
		return false;
	}
	state->buffer = wl_shm_pool_create_buffer(pool, 0,
		(int32_t)state->width, (int32_t)state->height,
		(int32_t)state->stride, state->format);
	wl_shm_pool_destroy(pool);
	return state->buffer != NULL;
}

/* Requests the copy once the compositor has described the buffer, damaging
 * the mapped window so the next output commit re-renders the scene (the
 * capture is taken from that committed buffer). */
static bool request_screencopy_copy(struct test_client *client,
	struct screencopy_state *state)
{
	for (int attempt = 0; attempt < 5 && state->buffer == NULL &&
			!state->failed; attempt++) {
		if (wl_display_roundtrip(client->display) < 0) {
			return false;
		}
		if (state->width > 0) {
			if (!make_shm_buffer(state)) {
				fprintf(stderr, "integration client: SHM buffer failed\n");
				return false;
			}
			zwlr_screencopy_frame_v1_copy(state->frame, state->buffer);
			wl_surface_attach(client->surface, client->buffer, 0, 0);
			wl_surface_damage(client->surface, 0, 0, INT32_MAX, INT32_MAX);
			wl_surface_commit(client->surface);
			if (wl_display_flush(client->display) < 0 && errno != EAGAIN) {
				fprintf(stderr, "integration client: could not flush "
					"screencopy request\n");
				return false;
			}
		}
	}
	if (state->buffer == NULL || state->failed) {
		fprintf(stderr, "integration client: screencopy buffer never arrived\n");
		return false;
	}
	return true;
}

/* `ready` lands with the compositor's next output commit: wait in poll
 * slices so a quiet connection does not hang forever. The idle headless
 * backend commits on a slow frame timer, so allow for a long tick. */
static bool wait_for_screencopy_ready(struct test_client *client,
	struct screencopy_state *state)
{
	for (int waited = 0; waited < 20000 && !state->ready && !state->failed;
			waited += 100) {
		struct pollfd pfd = {
			.fd = wl_display_get_fd(client->display),
			.events = POLLIN,
		};
		int n = poll(&pfd, 1, 100);
		if (n < 0 && errno != EINTR) {
			return false;
		}
		if (n > 0 && wl_display_dispatch(client->display) < 0) {
			return false;
		}
	}
	if (state->failed) {
		fprintf(stderr, "integration client: screencopy failed event\n");
		return false;
	}
	if (!state->ready || state->buffer == NULL) {
		fprintf(stderr, "integration client: screencopy never became ready\n");
		return false;
	}
	return true;
}

static bool screencopy_shows_window(const struct screencopy_state *state)
{
	/* The frame must contain the mapped window's pixel: the capture
	 * reflects the composited scene. */
	const uint32_t *pixels = state->pixels;
	size_t stride_words = state->stride / 4;
	for (uint32_t y = 0; y < state->height; y++) {
		for (uint32_t x = 0; x < state->width; x++) {
			if (pixels[y * stride_words + x] == 0xff404040U) {
				return true;
			}
		}
	}
	return false;
}

static void release_screencopy_state(struct screencopy_state *state)
{
	if (state->frame != NULL) {
		zwlr_screencopy_frame_v1_destroy(state->frame);
		state->frame = NULL;
	}
	if (state->buffer != NULL) {
		wl_buffer_destroy(state->buffer);
		state->buffer = NULL;
	}
	if (state->pixels != NULL && state->pixels != MAP_FAILED) {
		munmap(state->pixels, (size_t)state->stride * state->height);
		state->pixels = NULL;
	}
	if (state->fd >= 0) {
		close(state->fd);
		state->fd = -1;
	}
}

/* Captures a frame and verifies the mapped window's pixel is present: the
 * capture must reflect the composited scene, not just deliver any buffer. */
static bool exercise_screencopy(struct test_client *client)
{
	if (client->screencopy == NULL || client->output == NULL) {
		fprintf(stderr, "integration client: no screencopy or output global\n");
		return false;
	}

	struct screencopy_state state = {0};
	state.fd = -1;
	state.shm = client->shm;
	state.frame = zwlr_screencopy_manager_v1_capture_output(
		client->screencopy, 0 /* no overlay */, client->output);
	if (state.frame == NULL || zwlr_screencopy_frame_v1_add_listener(
			state.frame, &frame_listener, &state) != 0) {
		fprintf(stderr, "integration client: cannot start screencopy\n");
		return false;
	}

	bool ok = request_screencopy_copy(client, &state) &&
		wait_for_screencopy_ready(client, &state);
	if (ok) {
		ok = screencopy_shows_window(&state);
		if (!ok) {
			fprintf(stderr, "integration client: window pixel not in "
				"the capture\n");
		}
	}
	release_screencopy_state(&state);
	return ok;
}

static void registry_global(void *data, struct wl_registry *registry,
	uint32_t name, const char *interface, uint32_t version)
{
	struct test_client *client = data;
	if (strcmp(interface, wl_compositor_interface.name) == 0) {
		client->compositor = wl_registry_bind(registry, name,
			&wl_compositor_interface, min_version(version, 4));
	} else if (strcmp(interface, wl_shm_interface.name) == 0) {
		client->shm = wl_registry_bind(registry, name,
			&wl_shm_interface, 1);
	} else if (strcmp(interface, xdg_wm_base_interface.name) == 0) {
		client->wm_base = wl_registry_bind(registry, name,
			&xdg_wm_base_interface, min_version(version, 3));
		if (client->wm_base != NULL) {
			xdg_wm_base_add_listener(client->wm_base,
				&wm_base_listener, client);
		}
	} else if (strcmp(interface, wl_output_interface.name) == 0) {
		client->output = wl_registry_bind(registry, name,
			&wl_output_interface, min_version(version, 1));
	} else if (strcmp(interface, wl_seat_interface.name) == 0) {
		client->seat = wl_registry_bind(registry, name,
			&wl_seat_interface, min_version(version, 7));
	} else if (strcmp(interface,
			zwp_virtual_keyboard_manager_v1_interface.name) == 0) {
		client->virtual_keyboard_manager = wl_registry_bind(registry, name,
			&zwp_virtual_keyboard_manager_v1_interface, 1);
	} else if (strcmp(interface,
			zwlr_virtual_pointer_manager_v1_interface.name) == 0) {
		client->virtual_pointer_manager = wl_registry_bind(registry, name,
			&zwlr_virtual_pointer_manager_v1_interface, 2);
	} else if (strcmp(interface,
			zwlr_screencopy_manager_v1_interface.name) == 0) {
		client->screencopy = wl_registry_bind(registry, name,
			&zwlr_screencopy_manager_v1_interface, 1);
	} else if (strcmp(interface,
			klest_workspace_manager_v1_interface.name) == 0) {
		client->workspace_manager = wl_registry_bind(registry, name,
			&klest_workspace_manager_v1_interface, min_version(version, 2));
		if (client->workspace_manager != NULL) {
			klest_workspace_manager_v1_add_listener(
				client->workspace_manager, &workspace_listener, client);
		}
	}
}

static void registry_global_remove(void *data,
	struct wl_registry *registry, // NOSONAR: protocol callback ABI requires this type.
	uint32_t name)
{
	(void)data;
	(void)registry;
	(void)name;
}

static const struct wl_registry_listener registry_listener = {
	.global = registry_global,
	.global_remove = registry_global_remove,
};


static void destroy_client(struct test_client *client)
{
	if (client->virtual_keyboard != NULL) {
		zwp_virtual_keyboard_v1_destroy(client->virtual_keyboard);
	}
	if (client->virtual_keyboard_manager != NULL) {
		zwp_virtual_keyboard_manager_v1_destroy(
			client->virtual_keyboard_manager);
	}
	if (client->virtual_pointer != NULL) {
		zwlr_virtual_pointer_v1_destroy(client->virtual_pointer);
	}
	if (client->virtual_pointer_manager != NULL) {
		zwlr_virtual_pointer_manager_v1_destroy(
			client->virtual_pointer_manager);
	}
	if (client->seat != NULL) {
		wl_seat_destroy(client->seat);
	}
	if (client->screencopy != NULL) {
		zwlr_screencopy_manager_v1_destroy(client->screencopy);
	}
	if (client->output != NULL) {
		wl_output_destroy(client->output);
	}
	if (client->workspace_manager != NULL) {
		klest_workspace_manager_v1_destroy(client->workspace_manager);
	}
	if (client->toplevel != NULL) {
		xdg_toplevel_destroy(client->toplevel);
	}
	if (client->xdg_surface != NULL) {
		xdg_surface_destroy(client->xdg_surface);
	}
	if (client->surface != NULL) {
		wl_surface_destroy(client->surface);
	}
	if (client->buffer != NULL) {
		wl_buffer_destroy(client->buffer);
	}
	if (client->wm_base != NULL) {
		xdg_wm_base_destroy(client->wm_base);
	}
	if (client->shm != NULL) {
		wl_shm_destroy(client->shm);
	}
	if (client->compositor != NULL) {
		wl_compositor_destroy(client->compositor);
	}
	if (client->registry != NULL) {
		wl_registry_destroy(client->registry);
	}
	if (client->display != NULL) {
		(void)wl_display_roundtrip(client->display);
		wl_display_disconnect(client->display);
	}
}

static bool connect_client(struct test_client *client)
{
	client->display = wl_display_connect(NULL);
	if (client->display == NULL) {
		fprintf(stderr, "integration client: cannot connect to compositor\n");
		return false;
	}
	client->registry = wl_display_get_registry(client->display);
	if (client->registry == NULL || wl_registry_add_listener(client->registry,
			&registry_listener, client) != 0 ||
			wl_display_roundtrip(client->display) < 0) {
		fprintf(stderr, "integration client: registry roundtrip failed\n");
		return false;
	}
	if (client->compositor == NULL || client->shm == NULL ||
			client->wm_base == NULL || client->workspace_manager == NULL) {
		fprintf(stderr, "integration client: required Wayland global missing\n");
		return false;
	}
	return true;
}

/* Checks the workspace global reports a sane state and honours activate(),
 * including the focus side effects for windows left on the old workspace. */
static bool exercise_workspaces(struct test_client *client)
{
	if (wl_display_roundtrip(client->display) < 0) {
		fprintf(stderr, "integration client: workspace state roundtrip failed\n");
		return false;
	}
	if (client->workspace_count == 0 || client->active_workspace != 0) {
		fprintf(stderr, "integration client: unexpected initial workspace state\n");
		return false;
	}
	if (!client->window_seen || !client->window_title_seen) {
		fprintf(stderr, "integration client: workspace omitted the toplevel title\n");
		return false;
	}

	/* Switching away must defocus the window that stays behind. */
	client->window_active = true;
	klest_workspace_manager_v1_activate(client->workspace_manager, 1);
	if (wl_display_roundtrip(client->display) < 0) {
		fprintf(stderr, "integration client: workspace activate roundtrip failed\n");
		return false;
	}
	if (client->active_workspace != 1) {
		fprintf(stderr, "integration client: activate did not switch workspace\n");
		return false;
	}
	if (client->window_active) {
		fprintf(stderr, "integration client: window kept focus on the "
			"inactive workspace\n");
		return false;
	}

	/* Switching back must reactivate the window. The keyboard-less headless
	 * compositor never sets seat focus, so the xdg activated state is the
	 * observable contract here. */
	client->toplevel_activated = false;
	klest_workspace_manager_v1_activate(client->workspace_manager, 0);
	if (wl_display_roundtrip(client->display) < 0 ||
			client->active_workspace != 0) {
		fprintf(stderr, "integration client: activate back did not switch\n");
		return false;
	}
	if (!client->toplevel_activated) {
		fprintf(stderr, "integration client: window was not reactivated "
			"on return\n");
		return false;
	}
	return true;
}

static bool wait_for_configure(struct test_client *client)
{
	for (int attempt = 0; attempt < 5 && !client->configured; attempt++) {
		if (wl_display_roundtrip(client->display) < 0) {
			fprintf(stderr, "integration client: configure roundtrip failed\n");
			return false;
		}
	}
	if (!client->configured) {
		fprintf(stderr, "integration client: compositor sent no configure\n");
		return false;
	}
	return true;
}

static bool exercise_toplevel(struct test_client *client)
{
	client->surface = wl_compositor_create_surface(client->compositor);
	if (client->surface == NULL) {
		fprintf(stderr, "integration client: cannot create surface\n");
		return false;
	}
	client->xdg_surface = xdg_wm_base_get_xdg_surface(client->wm_base,
		client->surface);
	if (client->xdg_surface == NULL || xdg_surface_add_listener(
			client->xdg_surface, &xdg_surface_listener, client) != 0) {
		fprintf(stderr, "integration client: cannot create xdg surface\n");
		return false;
	}
	client->toplevel = xdg_surface_get_toplevel(client->xdg_surface);
	if (client->toplevel == NULL || xdg_toplevel_add_listener(client->toplevel,
			&toplevel_listener, client) != 0) {
		fprintf(stderr, "integration client: cannot create xdg toplevel\n");
		return false;
	}

	xdg_toplevel_set_title(client->toplevel, "Klest integration test");
	wl_surface_commit(client->surface);
	if (!wait_for_configure(client)) {
		return false;
	}

	client->buffer = klest_shm_buffer_create(client->shm, 32, 32,
			0xff404040U);
	if (client->buffer == NULL) {
		fprintf(stderr, "integration client: cannot create SHM buffer\n");
		return false;
	}
	wl_surface_attach(client->surface, client->buffer, 0, 0);
	wl_surface_damage(client->surface, 0, 0, 32, 32);
	wl_surface_commit(client->surface);
	if (wl_display_roundtrip(client->display) < 0) {
		fprintf(stderr, "integration client: map roundtrip failed\n");
		return false;
	}
	return true;
}

/* Exercises minimize, restore and maximize over the workspace protocol. */
static bool exercise_window_management(struct test_client *client)
{
	if (wl_display_roundtrip(client->display) < 0) {
		fprintf(stderr, "integration client: window state roundtrip failed\n");
		return false;
	}
	if (!client->window_seen) {
		fprintf(stderr, "integration client: no window announced\n");
		return false;
	}

	klest_workspace_manager_v1_minimize_toplevel(client->workspace_manager,
		client->window_id);
	if (wl_display_roundtrip(client->display) < 0 || !client->window_minimized) {
		fprintf(stderr, "integration client: minimize did not take effect\n");
		return false;
	}

	klest_workspace_manager_v1_activate_toplevel(client->workspace_manager,
		client->window_id);
	if (wl_display_roundtrip(client->display) < 0 || client->window_minimized) {
		fprintf(stderr, "integration client: restore did not take effect\n");
		return false;
	}

	klest_workspace_manager_v1_toggle_maximize_toplevel(
		client->workspace_manager, client->window_id);
	if (wl_display_roundtrip(client->display) < 0 || !client->window_maximized) {
		fprintf(stderr, "integration client: maximize did not take effect\n");
		return false;
	}
	return true;
}

/* Creates a transient popup parented to the toplevel: the compositor must find
 * the parent's scene tree, reparent the popup under it and send a configure. */
static bool exercise_popup(struct test_client *client)
{
	struct xdg_positioner *positioner =
		xdg_wm_base_create_positioner(client->wm_base);
	struct wl_surface *surface =
		wl_compositor_create_surface(client->compositor);
	struct xdg_surface *xdg_surface = surface != NULL ?
		xdg_wm_base_get_xdg_surface(client->wm_base, surface) : NULL;
	struct xdg_popup *popup = NULL;
	bool ok = positioner != NULL && xdg_surface != NULL &&
		xdg_surface_add_listener(xdg_surface, &popup_surface_listener,
			client) == 0;
	if (ok) {
		xdg_positioner_set_size(positioner, 16, 16);
		xdg_positioner_set_anchor_rect(positioner, 0, 0, 16, 16);
		popup = xdg_surface_get_popup(xdg_surface, client->xdg_surface,
			positioner);
		ok = popup != NULL &&
			xdg_popup_add_listener(popup, &popup_listener, client) == 0;
	}
	if (ok) {
		client->popup_configured = false;
		wl_surface_commit(surface);
		for (int attempt = 0; attempt < 5 && !client->popup_configured;
				attempt++) {
			if (wl_display_roundtrip(client->display) < 0) {
				ok = false;
				break;
			}
		}
		ok = ok && client->popup_configured;
		if (!ok) {
			fprintf(stderr, "integration client: popup never configured\n");
		}
	}

	if (popup != NULL) {
		xdg_popup_destroy(popup);
	}
	if (xdg_surface != NULL) {
		xdg_surface_destroy(xdg_surface);
	}
	if (surface != NULL) {
		wl_surface_destroy(surface);
	}
	if (positioner != NULL) {
		xdg_positioner_destroy(positioner);
	}
	(void)wl_display_roundtrip(client->display);
	return ok;
}

/* Drives the client-initiated xdg-toplevel requests. The compositor mirrors
 * maximize/minimize back over the workspace protocol, which is the observable
 * contract checked here; fullscreen only has to be handled without error. */
static bool exercise_client_requests(struct test_client *client)
{
	/* The window-management stage left the window maximized. */
	xdg_toplevel_unset_maximized(client->toplevel);
	if (wl_display_roundtrip(client->display) < 0 || client->window_maximized) {
		fprintf(stderr, "integration client: client unmaximize had no effect\n");
		return false;
	}

	xdg_toplevel_set_maximized(client->toplevel);
	if (wl_display_roundtrip(client->display) < 0 || !client->window_maximized) {
		fprintf(stderr, "integration client: client maximize had no effect\n");
		return false;
	}

	xdg_toplevel_set_fullscreen(client->toplevel, NULL);
	xdg_toplevel_unset_fullscreen(client->toplevel);
	if (wl_display_roundtrip(client->display) < 0) {
		fprintf(stderr, "integration client: fullscreen roundtrip failed\n");
		return false;
	}

	xdg_toplevel_set_minimized(client->toplevel);
	if (wl_display_roundtrip(client->display) < 0 || !client->window_minimized) {
		fprintf(stderr, "integration client: client minimize had no effect\n");
		return false;
	}
	return true;
}

/* Exercises defensive rejections that have no happy-path trigger: the shared
 * SHM allocator must reject bad arguments, and the workspace protocol must
 * ignore requests for ids that do not exist. */
static bool exercise_edge_cases(struct test_client *client)
{
	uint32_t pixels[4] = {0};
	if (klest_shm_buffer_create(NULL, 8, 8, 0) != NULL ||
			klest_shm_buffer_create(client->shm, 0, 8, 0) != NULL ||
			klest_shm_buffer_create(client->shm, 8, 0xffffffffU, 0) != NULL) {
		fprintf(stderr, "integration client: SHM allocator accepted bad args\n");
		return false;
	}
	if (klest_shm_buffer_create_from_data(NULL, 2, 2, 8, pixels) != NULL ||
			klest_shm_buffer_create_from_data(client->shm, 2, 2, 4, pixels) != NULL) {
		fprintf(stderr, "integration client: SHM image allocator accepted bad "
			"args\n");
		return false;
	}

	/* With valid dimensions and a live wl_shm, the allocator must still fail
	 * gracefully (NULL, no crash) when the backing temp file cannot be made.
	 * The Wayland connection is already established, so poking XDG_RUNTIME_DIR
	 * only affects the SHM temp-file path, not the live display. */
	char *saved_runtime = getenv("XDG_RUNTIME_DIR");
	char *saved_copy = saved_runtime != NULL ? strdup(saved_runtime) : NULL;
	char long_dir[4200];
	memset(long_dir, 'a', sizeof(long_dir) - 1);
	long_dir[sizeof(long_dir) - 1] = '\0';
	bool shm_env_ok =
		(unsetenv("XDG_RUNTIME_DIR") == 0 &&
			klest_shm_buffer_create(client->shm, 4, 4, 0) == NULL) &&
		(setenv("XDG_RUNTIME_DIR", long_dir, 1) == 0 &&
			klest_shm_buffer_create(client->shm, 4, 4, 0) == NULL) &&
		(setenv("XDG_RUNTIME_DIR", "/klest-nonexistent-runtime-dir", 1) == 0 &&
			klest_shm_buffer_create(client->shm, 4, 4, 0) == NULL);
	if (saved_copy != NULL) {
		(void)setenv("XDG_RUNTIME_DIR", saved_copy, 1);
		free(saved_copy);
	} else {
		(void)unsetenv("XDG_RUNTIME_DIR");
	}
	if (!shm_env_ok) {
		fprintf(stderr, "integration client: SHM allocator did not reject an "
			"unusable XDG_RUNTIME_DIR\n");
		return false;
	}

	/* An unknown toplevel id must be a silent no-op, not a crash. */
	klest_workspace_manager_v1_minimize_toplevel(client->workspace_manager,
		0xdeadbeefU);
	klest_workspace_manager_v1_activate_toplevel(client->workspace_manager,
		0xdeadbeefU);
	klest_workspace_manager_v1_toggle_maximize_toplevel(
		client->workspace_manager, 0xdeadbeefU);
	if (wl_display_roundtrip(client->display) < 0) {
		fprintf(stderr, "integration client: unknown-id roundtrip failed\n");
		return false;
	}
	return true;
}

static bool unmap_toplevel(struct test_client *client)
{
	wl_surface_attach(client->surface, NULL, 0, 0);
	wl_surface_commit(client->surface);
	/* window_closed must name OUR window: the XWayland scenario also gets
	 * close events for the X11 toplevel. */
	for (int attempt = 0; attempt < 5 &&
			client->closed_id != client->own_window_id; attempt++) {
		if (wl_display_roundtrip(client->display) < 0) {
			fprintf(stderr, "integration client: unmap roundtrip failed\n");
			return false;
		}
	}
	if (client->closed_id != client->own_window_id) {
		fprintf(stderr, "integration client: no window_closed event for "
			"our toplevel\n");
		return false;
	}
	return true;
}

static bool setup_xwayland_test_keyboard(struct test_client *client)
{
	if (client->seat == NULL || client->virtual_keyboard_manager == NULL) {
		fprintf(stderr, "integration client: virtual keyboard globals missing\n");
		return false;
	}
	client->virtual_keyboard =
		zwp_virtual_keyboard_manager_v1_create_virtual_keyboard(
			client->virtual_keyboard_manager, client->seat);
	if (client->virtual_keyboard == NULL) {
		fprintf(stderr, "integration client: cannot create virtual keyboard\n");
		return false;
	}

	struct xkb_context *context = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	struct xkb_keymap *keymap = context != NULL ?
		xkb_keymap_new_from_names(context, NULL, XKB_KEYMAP_COMPILE_NO_FLAGS) :
		NULL;
	char *text = keymap != NULL ? xkb_keymap_get_as_string(keymap,
		XKB_KEYMAP_FORMAT_TEXT_V1) : NULL;
	if (text == NULL) {
		if (keymap != NULL) {
			xkb_keymap_unref(keymap);
		}
		if (context != NULL) {
			xkb_context_unref(context);
		}
		fprintf(stderr, "integration client: cannot compile virtual keymap\n");
		return false;
	}
	if (keymap != NULL) {
		xkb_keymap_unref(keymap);
	}
	if (context != NULL) {
		xkb_context_unref(context);
	}

	const char *runtime_dir = getenv("XDG_RUNTIME_DIR");
	char path[4096];
	int length = runtime_dir != NULL ? snprintf(path, sizeof(path),
		"%s/xwayland-keymap-XXXXXX", runtime_dir) : -1;
	if (length < 0 || (size_t)length >= sizeof(path)) {
		free(text);
		fprintf(stderr, "integration client: invalid runtime dir for keymap\n");
		return false;
	}
	int fd = mkstemp(path);
	if (fd < 0) {
		free(text);
		perror("create virtual keymap");
		return false;
	}
	(void)unlink(path);
	size_t size = strlen(text) + 1;
	size_t offset = 0;
	while (offset < size) {
		ssize_t written = write(fd, text + offset, size - offset);
		if (written <= 0) {
			close(fd);
			free(text);
			perror("write virtual keymap");
			return false;
		}
		offset += (size_t)written;
	}
	free(text);
	zwp_virtual_keyboard_v1_keymap(client->virtual_keyboard,
		WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1, fd, (uint32_t)size);
	close(fd);
	if (wl_display_roundtrip(client->display) < 0) {
		fprintf(stderr, "integration client: virtual keymap was rejected\n");
		return false;
	}
	return true;
}

static bool marker_path(char *out, size_t size, const char *name)
{
	const char *dir = getenv("KLEST_TEST_XWAYLAND_DIR");
	if (dir == NULL || dir[0] == '\0') {
		fprintf(stderr, "integration client: XWayland marker directory missing\n");
		return false;
	}
	int length = snprintf(out, size, "%s/%s", dir, name);
	return length >= 0 && (size_t)length < size;
}

static bool create_marker(const char *name)
{
	char path[4096];
	if (!marker_path(path, sizeof(path), name)) {
		return false;
	}
	int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
	if (fd < 0) {
		perror("create XWayland marker");
		return false;
	}
	if (close(fd) != 0) {
		perror("close XWayland marker");
		return false;
	}
	return true;
}

/* Dispatches Wayland events while waiting, so protocol state stays fresh. */
static bool wait_for_marker(struct test_client *client, const char *name)
{
	char path[4096];
	if (!marker_path(path, sizeof(path), name)) {
		return false;
	}
	for (int waited = 0; waited < 10000; waited += 100) {
		if (access(path, F_OK) == 0) {
			return true;
		}
		struct pollfd descriptor = {
			.fd = wl_display_get_fd(client->display),
			.events = POLLIN,
		};
		int result = poll(&descriptor, 1, 100);
		if (result < 0 && errno != EINTR) {
			perror("poll XWayland marker");
			return false;
		}
		if (result > 0 && wl_display_dispatch(client->display) < 0) {
			fprintf(stderr, "integration client: Wayland connection failed\n");
			return false;
		}
	}
	fprintf(stderr, "integration client: '%s' marker never appeared\n", name);
	return false;
}

static bool settle_events(struct test_client *client, int duration_ms)
{
	for (int waited = 0; waited < duration_ms; waited += 100) {
		struct pollfd descriptor = {
			.fd = wl_display_get_fd(client->display),
			.events = POLLIN,
		};
		int result = poll(&descriptor, 1, 100);
		if (result < 0 && errno != EINTR) {
			perror("poll settle");
			return false;
		}
		if (result > 0 && wl_display_dispatch(client->display) < 0) {
			fprintf(stderr, "integration client: Wayland connection failed\n");
			return false;
		}
	}
	return true;
}

/* Flushes any pending requests, then dispatches Wayland events until the
 * predicate accepts the observed state (or a timeout passes): one polling
 * loop shared by every wait below. Callers send a request and immediately
 * wait for its observable effect, so the flush is what actually ships it. */
static bool wait_for_condition(struct test_client *client,
	bool (*accept)(struct test_client *), const char *description)
{
	if (wl_display_flush(client->display) < 0 && errno != EAGAIN) {
		fprintf(stderr, "integration client: Wayland connection failed\n");
		return false;
	}
	for (int waited = 0; waited < 5000 && !accept(client); waited += 100) {
		struct pollfd descriptor = {
			.fd = wl_display_get_fd(client->display),
			.events = POLLIN,
		};
		int result = poll(&descriptor, 1, 100);
		if (result < 0 && errno != EINTR) {
			perror("poll XWayland state");
			return false;
		}
		if (result > 0 && wl_display_dispatch(client->display) < 0) {
			fprintf(stderr, "integration client: Wayland connection failed\n");
			return false;
		}
	}
	if (!accept(client)) {
		fprintf(stderr, "integration client: %s\n", description);
		return false;
	}
	return true;
}

static bool pred_x11_focused(struct test_client *client)
{
	return client->x11_initial_seen && client->x11_active;
}

static bool pred_x11_configured(struct test_client *client)
{
	return client->x11_window_seen;
}

static bool pred_x11_inactive(struct test_client *client)
{
	return !client->x11_active;
}

static bool pred_x11_active(struct test_client *client)
{
	return client->x11_active;
}

static bool pred_x11_minimized(struct test_client *client)
{
	return client->x11_minimized;
}

static bool pred_x11_restored(struct test_client *client)
{
	return !client->x11_minimized && client->x11_active;
}

static bool pred_x11_maximized(struct test_client *client)
{
	return client->x11_maximized;
}

static bool pred_x11_unmaximized(struct test_client *client)
{
	return !client->x11_maximized;
}

static bool pred_x11_dialog(struct test_client *client)
{
	return client->x11_dialog_seen;
}

/* The headless output geometry the virtual pointer addresses map onto. */
#define TEST_OUTPUT_WIDTH 1280
#define TEST_OUTPUT_HEIGHT 720

/* Warps the compositor cursor to absolute layout coordinates. */
static bool pointer_warp(struct test_client *client, int x, int y)
{
	if (client->virtual_pointer == NULL) {
		client->virtual_pointer =
			zwlr_virtual_pointer_manager_v1_create_virtual_pointer(
				client->virtual_pointer_manager, client->seat);
		if (client->virtual_pointer == NULL) {
			fprintf(stderr, "integration client: cannot create virtual "
				"pointer\n");
			return false;
		}
		if (wl_display_flush(client->display) < 0) {
			return false;
		}
	}
	zwlr_virtual_pointer_v1_motion_absolute(client->virtual_pointer, 0,
		x, y, TEST_OUTPUT_WIDTH, TEST_OUTPUT_HEIGHT);
	zwlr_virtual_pointer_v1_frame(client->virtual_pointer);
	return wl_display_flush(client->display) >= 0;
}

/* Ends any interactive grab, like a real button release would. */
static bool pointer_release(struct test_client *client)
{
	zwlr_virtual_pointer_v1_button(client->virtual_pointer, 0, BTN_LEFT, 0);
	zwlr_virtual_pointer_v1_frame(client->virtual_pointer);
	return wl_display_flush(client->display) >= 0;
}

static bool wait_for_closed_id(struct test_client *client, uint32_t id)
{
	for (int waited = 0; waited < 5000 && client->closed_id != id;
			waited += 100) {
		struct pollfd descriptor = {
			.fd = wl_display_get_fd(client->display),
			.events = POLLIN,
		};
		int result = poll(&descriptor, 1, 100);
		if (result < 0 && errno != EINTR) {
			perror("poll window closed");
			return false;
		}
		if (result > 0 && wl_display_dispatch(client->display) < 0) {
			fprintf(stderr, "integration client: Wayland connection failed\n");
			return false;
		}
	}
	if (client->closed_id != id) {
		fprintf(stderr, "integration client: window %u was never closed\n", id);
		return false;
	}
	return true;
}

/* Full XWayland session — the observable side of the M3b/M3c window work:
 * X11 window mapping and focus interplay with a Wayland window, minimize and
 * maximize driven through the workspace protocol (with the EWMH hints the
 * X11 client verifies), the X11 client's own minimize request, a transient
 * dialog tracked as a toplevel, override-redirect exclusion, activation
 * request and mid-session close. */
static bool exercise_xwayland_scenario(struct test_client *client)
{
	/* The X11 client waits for this marker: our virtual keyboard is what
	 * triggers Klest's deferred XWayland startup. */
	if (!setup_xwayland_test_keyboard(client) || !create_marker("x11-ready")) {
		return false;
	}
	if (!wait_for_condition(client, pred_x11_focused,
			"X11 window was never announced with focus")) {
		return false;
	}

	/* Rendezvous: let the X11 client reconfigure and retitle now that the
	 * initial mapping is fully observed. */
	if (!create_marker("x11-configure") ||
			!wait_for_condition(client, pred_x11_configured,
				"X11 window was not reconfigured with its title")) {
		return false;
	}

	/* Mapping our own Wayland window must take focus away from the X11 one. */
	if (!exercise_toplevel(client) ||
			!wait_for_condition(client, pred_x11_inactive,
				"X11 window kept focus after our window mapped")) {
		return false;
	}

	/* Minimize through the workspace protocol, then restore from another
	 * workspace via activate_toplevel (the taskbar path). */
	klest_workspace_manager_v1_minimize_toplevel(client->workspace_manager,
		client->x11_window_id);
	if (!wait_for_condition(client, pred_x11_minimized,
			"X11 window was not minimized through the protocol")) {
		return false;
	}
	klest_workspace_manager_v1_activate(client->workspace_manager, 1);
	if (wl_display_roundtrip(client->display) < 0 ||
			client->active_workspace != 1) {
		fprintf(stderr, "integration client: workspace switch failed\n");
		return false;
	}
	klest_workspace_manager_v1_activate_toplevel(client->workspace_manager,
		client->x11_window_id);
	if (!wait_for_condition(client, pred_x11_restored,
			"X11 window was not restored and focused from another workspace")) {
		return false;
	}

	/* Maximize through the protocol; the X11 client confirms the EWMH hint
	 * made it to the X server before we toggle back. */
	klest_workspace_manager_v1_toggle_maximize_toplevel(
		client->workspace_manager, client->x11_window_id);
	if (!wait_for_condition(client, pred_x11_maximized,
			"X11 window was not maximized through the protocol")) {
		return false;
	}
	if (!create_marker("x11-wm-check") ||
			!wait_for_marker(client, "x11-wm-checked")) {
		return false;
	}
	klest_workspace_manager_v1_toggle_maximize_toplevel(
		client->workspace_manager, client->x11_window_id);
	if (!wait_for_condition(client, pred_x11_unmaximized,
			"X11 window stayed maximized after the toggle")) {
		return false;
	}

	/* The X11 client maximizes itself through _NET_WM_STATE (Add, Remove):
	 * both requests must translate to maximize toggles. */
	if (!create_marker("x11-selfmax") ||
			!wait_for_condition(client, pred_x11_maximized,
				"X11 self-maximize request was ignored")) {
		return false;
	}
	if (!create_marker("x11-selfmax-off") ||
			!wait_for_condition(client, pred_x11_unmaximized,
				"X11 self-unmaximize request was ignored")) {
		return false;
	}

	/* The X11 client moves itself: the WM-mediated configure round trip must
	 * complete (the client confirms it got its new geometry). */
	if (!create_marker("x11-move") || !wait_for_marker(client, "x11-moved")) {
		return false;
	}

	/* Interactive resize started by the X11 client (_NET_WM_MOVERESIZE):
	 * the grab follows the pointer and grants the new geometry. */
	if (!pointer_warp(client, 210, 144)) {
		return false;
	}
	if (!create_marker("x11-resize") ||
			!wait_for_marker(client, "x11-resizing")) {
		return false;
	}
	/* Let the client message travel to the compositor (X11 relay adds a
	 * visible latency) and the grab arm before driving it. */
	if (!settle_events(client, 400)) {
		return false;
	}
	if (!pointer_warp(client, 260, 170) || !pointer_release(client)) {
		return false;
	}
	if (!wait_for_marker(client, "x11-resized")) {
		return false;
	}

	/* Interactive move started the same way: the drag repositions the
	 * window, and the client sees the new position. */
	if (!pointer_warp(client, 100, 100)) {
		return false;
	}
	if (!create_marker("x11-move-grab") ||
			!wait_for_marker(client, "x11-moving")) {
		return false;
	}
	if (!settle_events(client, 400)) {
		return false;
	}
	if (!pointer_warp(client, 150, 130) || !pointer_release(client)) {
		return false;
	}
	if (!wait_for_marker(client, "x11-move-grabbed")) {
		return false;
	}

	/* The X11 client minimizes itself (WM_CHANGE_STATE) and is restored the
	 * same taskbar way. */
	if (!create_marker("x11-self") ||
			!wait_for_condition(client, pred_x11_minimized,
				"X11 self-minimize request was ignored")) {
		return false;
	}
	klest_workspace_manager_v1_activate_toplevel(client->workspace_manager,
		client->x11_window_id);
	if (!wait_for_condition(client, pred_x11_restored,
			"X11 window was not restored after its self-minimize")) {
		return false;
	}

	/* A transient (WM_TRANSIENT_FOR) dialog is a regular application toplevel. */
	if (!create_marker("x11-dialog") ||
			!wait_for_condition(client, pred_x11_dialog,
				"X11 transient dialog was never announced as a toplevel")) {
		return false;
	}
	if (!create_marker("x11-dialog-close") ||
			!wait_for_closed_id(client, client->x11_dialog_id)) {
		return false;
	}

	/* Override-redirect X11 surfaces are not application toplevels: none
	 * of them may show up as a workspace window (main window, our window and
	 * the closed dialog are the only tracked ids). */
	if (!create_marker("x11-or") || !wait_for_marker(client, "x11-or-done")) {
		return false;
	}
	if (!settle_events(client, 300) || client->seen_count != 3) {
		fprintf(stderr, "integration client: override-redirect surface was "
			"tracked as a toplevel\n");
		return false;
	}

	/* An X11 activation request must steal focus back from our window. */
	if (!create_marker("x11-activate") ||
			!wait_for_condition(client, pred_x11_active,
				"X11 activation request did not give it focus")) {
		return false;
	}

	/* Closing the X11 window mid-session must close its workspace window. */
	if (!create_marker("x11-close") ||
			!wait_for_closed_id(client, client->x11_window_id)) {
		return false;
	}

	return unmap_toplevel(client);
}

int main(int argc, char *argv[])
{
	bool xwayland_only = argc == 2 &&
		strcmp(argv[1], "--xwayland-only") == 0;
	if (argc > 2 || (argc == 2 && !xwayland_only)) {
		fprintf(stderr, "usage: %s [--xwayland-only]\n", argv[0]);
		return 2;
	}

	struct test_client client = {0};
	bool ok = connect_client(&client);
	if (ok && xwayland_only) {
		ok = exercise_xwayland_scenario(&client);
	} else if (ok) {
		ok = exercise_toplevel(&client) && exercise_screencopy(&client) &&
			exercise_popup(&client) && exercise_window_management(&client) &&
			exercise_workspaces(&client) && exercise_client_requests(&client) &&
			exercise_edge_cases(&client) && unmap_toplevel(&client);
	}
	destroy_client(&client);
	return ok ? 0 : 1;
}
