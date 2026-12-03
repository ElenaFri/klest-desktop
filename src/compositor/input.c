/*
 * Klest — input handling: seat, keyboards and pointer/cursor.
 *
 * Forwards input to focused clients, drives interactive move/resize, and
 * handles a small set of compositor keybindings (Alt + key).
 */

#define _POSIX_C_SOURCE 200809L

#include <stdlib.h>

#include <wayland-server-core.h>
#include <wayland-server-protocol.h>

#include <wlr/backend.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_data_device.h>
#include <wlr/types/wlr_input_device.h>
#include <wlr/types/wlr_keyboard.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_pointer.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/types/wlr_virtual_keyboard_v1.h>
#include <wlr/types/wlr_virtual_pointer_v1.h>
#include <wlr/types/wlr_xcursor_manager.h>
#include <wlr/util/log.h>

#include <xkbcommon/xkbcommon.h>

#include "server.h"
#include "startup.h"
#include "view.h"
#include "workspace.h"
#include "config/config.h"
#include "bindings.h"

/* The modifier bits in bindings.h must stay in sync with wlroots. */
_Static_assert(KLEST_MOD_ALT == WLR_MODIFIER_ALT &&
	KLEST_MOD_SHIFT == WLR_MODIFIER_SHIFT,
	"klest modifier bits must match wlroots");

struct klest_keyboard {
	struct wl_list link; /* klest_server.keyboards */
	struct klest_server *server;
	struct wlr_keyboard *wlr_keyboard;
	/* True for physical keyboards, whose keymap Klest owns. Only these are
	 * re-keymapped on SIGHUP; virtual keyboards drive their own keymap, so a
	 * reload must not clobber it. */
	bool managed_keymap;

	struct wl_listener modifiers;
	struct wl_listener key;
	struct wl_listener destroy;
};

static void process_cursor_motion(struct klest_server *server, uint32_t time)
{
	if (server->cursor_mode == KLEST_CURSOR_MOVE) {
		klest_process_cursor_move(server);
		return;
	}
	if (server->cursor_mode == KLEST_CURSOR_RESIZE) {
		klest_process_cursor_resize(server);
		return;
	}

	double sx;
	double sy;
	struct wlr_surface *surface = NULL;
	struct klest_toplevel *toplevel = klest_toplevel_at(server,
		server->cursor->x, server->cursor->y, &surface, &sx, &sy);

	if (toplevel == NULL) {
		wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr, "default");
	}

	struct wlr_seat *seat = server->seat;
	if (surface != NULL) {
		wlr_seat_pointer_notify_enter(seat, surface, sx, sy);
		wlr_seat_pointer_notify_motion(seat, time, sx, sy);
	} else {
		wlr_seat_pointer_clear_focus(seat);
	}
}

static void cursor_motion(struct wl_listener *listener, void *data)
{
	struct klest_server *server = wl_container_of(listener, server, cursor_motion);
	struct wlr_pointer_motion_event *event = data;

	wlr_cursor_move(server->cursor, &event->pointer->base,
		event->delta_x, event->delta_y);
	process_cursor_motion(server, event->time_msec);
}

static void cursor_motion_absolute(struct wl_listener *listener, void *data)
{
	struct klest_server *server =
		wl_container_of(listener, server, cursor_motion_absolute);
	struct wlr_pointer_motion_absolute_event *event = data;

	wlr_cursor_warp_absolute(server->cursor, &event->pointer->base,
		event->x, event->y);
	process_cursor_motion(server, event->time_msec);
}

static void cursor_button(struct wl_listener *listener, void *data)
{
	struct klest_server *server = wl_container_of(listener, server, cursor_button);
	struct wlr_pointer_button_event *event = data;

	wlr_seat_pointer_notify_button(server->seat, event->time_msec,
		event->button, event->state);

	if (event->state == WL_POINTER_BUTTON_STATE_RELEASED) {
		klest_reset_cursor_mode(server);
		return;
	}

	double sx;
	double sy;
	struct wlr_surface *surface = NULL;
	struct klest_toplevel *toplevel = klest_toplevel_at(server,
		server->cursor->x, server->cursor->y, &surface, &sx, &sy);
	klest_focus_toplevel(toplevel);
}

static void cursor_axis(struct wl_listener *listener, void *data)
{
	struct klest_server *server = wl_container_of(listener, server, cursor_axis);
	struct wlr_pointer_axis_event *event = data;

	wlr_seat_pointer_notify_axis(server->seat, event->time_msec,
		event->orientation, event->delta, event->delta_discrete,
		event->source, event->relative_direction);
}

static void cursor_frame(struct wl_listener *listener, void *data)
{
	struct klest_server *server = wl_container_of(listener, server, cursor_frame);
	(void)data;
	wlr_seat_pointer_notify_frame(server->seat);
}

static void cycle_focus(struct klest_server *server)
{
	struct wlr_surface *focused_surface =
		server->seat->keyboard_state.focused_surface;
	if (focused_surface != NULL) {
		focused_surface = wlr_surface_get_root_surface(focused_surface);
	}
	struct klest_toplevel *toplevel;
	wl_list_for_each(toplevel, &server->toplevels, link) {
		if (toplevel->workspace == server->workspaces.active &&
				!toplevel->minimized && toplevel->surface != focused_surface) {
			klest_focus_toplevel(toplevel);
			return;
		}
	}
}

/* Spawns a configured command, logging when the binding is left unset. */
static void spawn_configured(const char *cmd, const char *key)
{
	if (cmd == NULL || cmd[0] == '\0') {
		wlr_log(WLR_INFO, "no command configured ([keybindings] %s)", key);
		return;
	}
	klest_startup_exec(cmd);
}

/* Applies a resolved binding to the server. */
static void execute_binding(struct klest_server *server,
	const struct klest_binding *binding)
{
	const struct klest_config *cfg = server->config;
	switch (binding->action) {
	case KLEST_ACTION_QUIT:
		wl_display_terminate(server->display);
		break;
	case KLEST_ACTION_SPAWN_TERMINAL:
		spawn_configured(cfg != NULL ? cfg->terminal : NULL, "terminal");
		break;
	case KLEST_ACTION_SPAWN_LAUNCHER:
		spawn_configured(cfg != NULL ? cfg->launcher : NULL, "launcher");
		break;
	case KLEST_ACTION_MINIMIZE_FOCUSED:
		klest_workspace_minimize_focused(server);
		break;
	case KLEST_ACTION_TOGGLE_MAXIMIZE_FOCUSED:
		klest_workspace_toggle_maximize_focused(server);
		break;
	case KLEST_ACTION_CYCLE_FOCUS:
		cycle_focus(server);
		break;
	case KLEST_ACTION_ACTIVATE_WORKSPACE:
		klest_workspace_activate(server, binding->workspace);
		break;
	case KLEST_ACTION_MOVE_FOCUSED_TO_WORKSPACE:
		klest_workspace_move_focused(server, binding->workspace);
		break;
	case KLEST_ACTION_NONE:
		break;
	}
}

/* Applies a resolved binding to the server. */
static void keyboard_handle_modifiers(struct wl_listener *listener, void *data)
{
	struct klest_keyboard *keyboard =
		wl_container_of(listener, keyboard, modifiers);
	(void)data;

	wlr_seat_set_keyboard(keyboard->server->seat, keyboard->wlr_keyboard);
	wlr_seat_keyboard_notify_modifiers(keyboard->server->seat,
		&keyboard->wlr_keyboard->modifiers);
}

static void keyboard_handle_key(struct wl_listener *listener, void *data)
{
	struct klest_keyboard *keyboard = wl_container_of(listener, keyboard, key);
	struct klest_server *server = keyboard->server;
	struct wlr_keyboard_key_event *event = data;

	/* libinput keycode -> xkbcommon keycode. */
	uint32_t keycode = event->keycode + 8;
	const xkb_keysym_t *syms;
	int nsyms = xkb_state_key_get_syms(
		keyboard->wlr_keyboard->xkb_state, keycode, &syms);

	bool handled = false;
	uint32_t modifiers = wlr_keyboard_get_modifiers(keyboard->wlr_keyboard);
	if ((modifiers & WLR_MODIFIER_ALT) &&
			event->state == WL_KEYBOARD_KEY_STATE_PRESSED) {
		const char *key_name = xkb_keymap_key_get_name(
			keyboard->wlr_keyboard->keymap, keycode);
		struct klest_binding binding;
		if (klest_bindings_workspace(modifiers, key_name, &binding)) {
			execute_binding(server, &binding);
			handled = true;
		}
		for (int i = 0; i < nsyms; i++) {
			if (klest_bindings_action(syms[i], &binding)) {
				execute_binding(server, &binding);
				handled = true;
			}
		}
	}

	if (!handled) {
		wlr_seat_set_keyboard(server->seat, keyboard->wlr_keyboard);
		wlr_seat_keyboard_notify_key(server->seat, event->time_msec,
			event->keycode, event->state);
	}
}

static void keyboard_handle_destroy(struct wl_listener *listener, void *data)
{
	struct klest_keyboard *keyboard =
		wl_container_of(listener, keyboard, destroy);
	(void)data;

	wl_list_remove(&keyboard->modifiers.link);
	wl_list_remove(&keyboard->key.link);
	wl_list_remove(&keyboard->destroy.link);
	wl_list_remove(&keyboard->link);
	free(keyboard);
}

/* Builds xkb rule names from config, mapping empty fields to NULL so xkb keeps
 * its compiled-in defaults (RMLVO) for those. */
static struct xkb_rule_names keymap_rules(const struct klest_config *cfg)
{
	struct xkb_rule_names rules = {0};
	if (cfg == NULL) {
		return rules;
	}
	if (cfg->keyboard_layout[0] != '\0') {
		rules.layout = cfg->keyboard_layout;
	}
	if (cfg->keyboard_variant[0] != '\0') {
		rules.variant = cfg->keyboard_variant;
	}
	if (cfg->keyboard_model[0] != '\0') {
		rules.model = cfg->keyboard_model;
	}
	if (cfg->keyboard_options[0] != '\0') {
		rules.options = cfg->keyboard_options;
	}
	return rules;
}

/* Compiles the configured keymap and applies it to `wlr_keyboard`. Returns false
 * only when compilation fails; a NULL context is reported but not fatal. */
static bool apply_configured_keymap(struct klest_server *server,
	struct wlr_keyboard *wlr_keyboard)
{
	struct xkb_context *context = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	if (context == NULL) {
		wlr_log(WLR_ERROR, "failed to create XKB context");
		return false;
	}
	struct xkb_rule_names rules = keymap_rules(server->config);
	struct xkb_keymap *keymap = xkb_keymap_new_from_names(context, &rules,
		XKB_KEYMAP_COMPILE_NO_FLAGS);
	bool ok = keymap != NULL &&
		wlr_keyboard_set_keymap(wlr_keyboard, keymap);
	xkb_keymap_unref(keymap);
	xkb_context_unref(context);
	return ok;
}

/* `apply_default_keymap` compiles and sets the config keymap now; `reload_managed`
 * marks the keyboard for re-keymapping on SIGHUP. They differ for virtual
 * keyboards, which may take Klest's keymap initially but then drive their own,
 * so a reload must not clobber it. */
static void server_new_keyboard(struct klest_server *server,
	struct wlr_input_device *device, bool apply_default_keymap,
	bool reload_managed)
{
	struct wlr_keyboard *wlr_keyboard = wlr_keyboard_from_input_device(device);

	struct klest_keyboard *keyboard = calloc(1, sizeof(*keyboard));
	if (keyboard == NULL) {
		return;
	}
	keyboard->server = server;
	keyboard->wlr_keyboard = wlr_keyboard;
	keyboard->managed_keymap = reload_managed;

	if (apply_default_keymap && !apply_configured_keymap(server, wlr_keyboard)) {
		wlr_log(WLR_ERROR, "failed to set keyboard keymap");
		free(keyboard);
		return;
	}

	int32_t rate = 25;
	int32_t delay = 600;
	if (server->config != NULL) {
		rate = server->config->keyboard_repeat_rate;
		delay = server->config->keyboard_repeat_delay;
	}
	wlr_keyboard_set_repeat_info(wlr_keyboard, rate, delay);

	keyboard->modifiers.notify = keyboard_handle_modifiers;
	wl_signal_add(&wlr_keyboard->events.modifiers, &keyboard->modifiers);
	keyboard->key.notify = keyboard_handle_key;
	wl_signal_add(&wlr_keyboard->events.key, &keyboard->key);
	keyboard->destroy.notify = keyboard_handle_destroy;
	wl_signal_add(&device->events.destroy, &keyboard->destroy);

	wlr_seat_set_keyboard(server->seat, wlr_keyboard);
	wl_list_insert(&server->keyboards, &keyboard->link);
}

void klest_input_reload_keyboards(struct klest_server *server)
{
	int32_t rate = 25;
	int32_t delay = 600;
	if (server->config != NULL) {
		rate = server->config->keyboard_repeat_rate;
		delay = server->config->keyboard_repeat_delay;
	}

	struct klest_keyboard *keyboard;
	wl_list_for_each(keyboard, &server->keyboards, link) {
		if (keyboard->managed_keymap &&
				!apply_configured_keymap(server, keyboard->wlr_keyboard)) {
			wlr_log(WLR_ERROR, "failed to reload keyboard keymap");
		}
		wlr_keyboard_set_repeat_info(keyboard->wlr_keyboard, rate, delay);
	}
}

static void server_new_pointer(struct klest_server *server,
	struct wlr_input_device *device)
{
	wlr_cursor_attach_input_device(server->cursor, device);
}

/* Reflects the connected devices in the seat capabilities. */
static void update_seat_capabilities(struct klest_server *server)
{
	uint32_t caps = WL_SEAT_CAPABILITY_POINTER;
	if (!wl_list_empty(&server->keyboards)) {
		caps |= WL_SEAT_CAPABILITY_KEYBOARD;
	}
	wlr_seat_set_capabilities(server->seat, caps);
}

static void server_new_input(struct wl_listener *listener, void *data)
{
	struct klest_server *server = wl_container_of(listener, server, new_input);
	struct wlr_input_device *device = data;

	switch (device->type) {
	case WLR_INPUT_DEVICE_KEYBOARD:
		server_new_keyboard(server, device, true, true);
		break;
	case WLR_INPUT_DEVICE_POINTER:
		server_new_pointer(server, device);
		break;
	default:
		break;
	}

	update_seat_capabilities(server);
}

static void start_pending_xwayland(void *data)
{
	struct klest_server *server = data;
	server->xwayland_start_idle = NULL;
	if (server->xwayland_pending) {
		(void)klest_server_xwayland_start(server);
	}
}

/* Virtual keyboards/pointers (wlr-virtual-keyboard/pointer protocols) feed the
 * same input paths as real devices, which keeps the seat handling uniform and
 * lets automated tests drive the compositor. */
static void server_new_virtual_keyboard(struct wl_listener *listener, void *data)
{
	struct klest_server *server =
		wl_container_of(listener, server, virtual_keyboard);
	struct wlr_virtual_keyboard_v1 *virtual = data;
	/* A client-provided keymap wins; otherwise Klest applies its default. The
	 * keyboard is not reload-managed: the client owns its keymap thereafter. */
	server_new_keyboard(server, &virtual->keyboard.base,
		!virtual->has_keymap, false);
	update_seat_capabilities(server);
	if (server->xwayland_pending && server->xwayland_start_idle == NULL) {
		struct wl_event_loop *loop =
			wl_display_get_event_loop(server->display);
		server->xwayland_start_idle = wl_event_loop_add_idle(loop,
			start_pending_xwayland, server);
		if (server->xwayland_start_idle == NULL) {
			wlr_log(WLR_ERROR, "failed to defer XWayland startup");
			(void)klest_server_xwayland_start(server);
		}
	}
}

static void server_new_virtual_pointer(struct wl_listener *listener, void *data)
{
	struct klest_server *server =
		wl_container_of(listener, server, virtual_pointer);
	struct wlr_virtual_pointer_v1_new_pointer_event *event = data;
	server_new_pointer(server, &event->new_pointer->pointer.base);
	update_seat_capabilities(server);
}

static void seat_request_cursor(struct wl_listener *listener, void *data)
{
	struct klest_server *server =
		wl_container_of(listener, server, request_cursor);
	struct wlr_seat_pointer_request_set_cursor_event *event = data;
	struct wlr_seat_client *focused_client =
		server->seat->pointer_state.focused_client;

	/* Only honour the request if it comes from the focused client. */
	if (focused_client == event->seat_client) {
		wlr_cursor_set_surface(server->cursor, event->surface,
			event->hotspot_x, event->hotspot_y);
	}
}

static void seat_request_set_selection(struct wl_listener *listener, void *data)
{
	struct klest_server *server =
		wl_container_of(listener, server, request_set_selection);
	struct wlr_seat_request_set_selection_event *event = data;
	wlr_seat_set_selection(server->seat, event->source, event->serial);
}

void klest_input_init(struct klest_server *server)
{
	wl_list_init(&server->keyboards);
	server->cursor_mode = KLEST_CURSOR_PASSTHROUGH;

	/* Configured keybinding keys overlay the built-in defaults. */
	klest_bindings_init(server->config);


	server->cursor = wlr_cursor_create();
	wlr_cursor_attach_output_layout(server->cursor, server->output_layout);
	server->cursor_mgr = wlr_xcursor_manager_create(NULL, 24);

	server->cursor_motion.notify = cursor_motion;
	wl_signal_add(&server->cursor->events.motion, &server->cursor_motion);
	server->cursor_motion_absolute.notify = cursor_motion_absolute;
	wl_signal_add(&server->cursor->events.motion_absolute,
		&server->cursor_motion_absolute);
	server->cursor_button.notify = cursor_button;
	wl_signal_add(&server->cursor->events.button, &server->cursor_button);
	server->cursor_axis.notify = cursor_axis;
	wl_signal_add(&server->cursor->events.axis, &server->cursor_axis);
	server->cursor_frame.notify = cursor_frame;
	wl_signal_add(&server->cursor->events.frame, &server->cursor_frame);

	server->new_input.notify = server_new_input;
	wl_signal_add(&server->backend->events.new_input, &server->new_input);

	/* Virtual input protocols: clients may create virtual keyboards/pointers
	 * (automation, testing). They go through the same paths as real devices. */
	server->virtual_keyboard_mgr =
		wlr_virtual_keyboard_manager_v1_create(server->display);
	server->virtual_keyboard.notify = server_new_virtual_keyboard;
	wl_signal_add(&server->virtual_keyboard_mgr->events.new_virtual_keyboard,
		&server->virtual_keyboard);
	server->virtual_pointer_mgr =
		wlr_virtual_pointer_manager_v1_create(server->display);
	server->virtual_pointer.notify = server_new_virtual_pointer;
	wl_signal_add(&server->virtual_pointer_mgr->events.new_virtual_pointer,
		&server->virtual_pointer);

	server->seat = wlr_seat_create(server->display, "seat0");
	server->request_cursor.notify = seat_request_cursor;
	wl_signal_add(&server->seat->events.request_set_cursor,
		&server->request_cursor);
	server->request_set_selection.notify = seat_request_set_selection;
	wl_signal_add(&server->seat->events.request_set_selection,
		&server->request_set_selection);
}
