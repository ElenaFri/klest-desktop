/*
 * Klest — Wayland compositor server (ADR 0002, 0004).
 *
 * Brings up the display, backend, renderer and scene, then wires in the window
 * (xdg-shell), layer-shell and input subsystems. Desktop backgrounds are
 * standalone layer-shell clients (ADR 0009).
 */

#define _POSIX_C_SOURCE 200809L

#include "server.h"
#include "bindings.h"
#include "startup.h"
#include "workspace.h"
#include "config/config.h"

#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <wlr/backend.h>
#include <wlr/render/allocator.h>
#include <wlr/render/wlr_renderer.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_data_device.h>
#include <wlr/types/wlr_output.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/types/wlr_screencopy_v1.h>
#include <wlr/types/wlr_subcompositor.h>
#include <wlr/types/wlr_xcursor_manager.h>
#include <wlr/util/log.h>
#include <wlr/xwayland.h>



static int terminate_on_signal(int signal_number, void *data)
{
	(void)signal_number;
	struct klest_server *server = data;
	wl_display_terminate(server->display);
	return 0;
}

/* SIGHUP: reload the configuration file in place and re-apply the settings the
 * compositor owns. Keybinding commands (terminal/launcher) are read from config
 * on every spawn, so they pick up changes with no extra work; keyboards need an
 * explicit refresh. Standalone components reload on their own SIGHUP. */
static int reload_on_signal(int signal_number, void *data)
{
	(void)signal_number;
	struct klest_server *server = data;
	if (server->config != NULL) {
		klest_config_load(server->config, NULL);
		klest_input_reload_keyboards(server);
		klest_bindings_init(server->config);
		wlr_log(WLR_INFO, "configuration reloaded");
	}
	return 0;
}

static void remove_termination_signals(struct klest_server *server)
{
	for (size_t i = 0; i < 2; i++) {
		if (server->termination_signals[i] != NULL) {
			wl_event_source_remove(server->termination_signals[i]);
			server->termination_signals[i] = NULL;
		}
	}
	if (server->reload_signal != NULL) {
		wl_event_source_remove(server->reload_signal);
		server->reload_signal = NULL;
	}
}

static void run_configured_startup(struct klest_server *server)
{
	if (server->startup_started) {
		return;
	}
	server->startup_started = true;
	klest_startup_run(server->config);
}

/* How long to wait for XWayland's "ready" before starting the session
 * without X11. Overridable so tests can keep it short. */
#define KLEST_XWAYLAND_READY_TIMEOUT_MS 5000

static int xwayland_ready_timeout_ms(void)
{
	const char *configured = getenv("KLEST_XWAYLAND_TIMEOUT_MS");
	if (configured != NULL && configured[0] != '\0') {
		int value = atoi(configured);
		if (value > 0) {
			return value;
		}
	}
	return KLEST_XWAYLAND_READY_TIMEOUT_MS;
}

/* wlroots 0.18 emits no public signal when Xwayland dies before becoming
 * ready: without this timeout the session commands would wait forever for
 * an X server that will never answer. Start the session without X11
 * instead — a late `ready` is still honored (it only publishes DISPLAY). */
static int xwayland_ready_timeout(void *data)
{
	struct klest_server *server = data;
	(void)wl_event_source_timer_update(server->xwayland_ready_timer, 0);
	if (!server->startup_started) {
		wlr_log(WLR_ERROR,
			"XWayland not ready in time; starting session without X11");
		run_configured_startup(server);
	}
	return 0;
}

static void arm_xwayland_ready_timer(struct klest_server *server)
{
	struct wl_event_loop *loop = wl_display_get_event_loop(server->display);
	server->xwayland_ready_timer =
		wl_event_loop_add_timer(loop, xwayland_ready_timeout, server);
	if (server->xwayland_ready_timer == NULL) {
		wlr_log(WLR_ERROR, "failed to arm the XWayland ready timer");
		return;
	}
	(void)wl_event_source_timer_update(server->xwayland_ready_timer,
		xwayland_ready_timeout_ms());
}

static void disarm_xwayland_ready_timer(struct klest_server *server)
{
	if (server->xwayland_ready_timer != NULL) {
		wl_event_source_remove(server->xwayland_ready_timer);
		server->xwayland_ready_timer = NULL;
	}
}

static void xwayland_ready(struct wl_listener *listener, void *data)
{
	struct klest_server *server = wl_container_of(listener, server,
		xwayland_ready);
	(void)data;

	disarm_xwayland_ready_timer(server);
	const char *display = server->xwayland->display_name;
	if (display != NULL && display[0] != '\0') {
		if (setenv("DISPLAY", display, true) != 0) {
			wlr_log(WLR_ERROR, "failed to publish XWayland DISPLAY");
		}
		wlr_log(WLR_INFO, "XWayland ready on DISPLAY=%s", display);
	}
	run_configured_startup(server);
}

bool klest_server_xwayland_start(struct klest_server *server)
{
	if (server->xwayland != NULL) {
		return true;
	}
	if (!klest_xwayland_init(server)) {
		server->xwayland_pending = false;
		if (server->event_loop_running) {
			run_configured_startup(server);
		}
		return false;
	}
	server->xwayland_ready.notify = xwayland_ready;
	wl_signal_add(&server->xwayland->events.ready, &server->xwayland_ready);
	arm_xwayland_ready_timer(server);
	server->xwayland_pending = false;
	return true;
}

static void output_frame(struct wl_listener *listener, void *data)
{
	struct klest_output *output = wl_container_of(listener, output, frame);
	(void)data;

	struct wlr_scene_output *scene_output =
		wlr_scene_get_scene_output(output->server->scene, output->wlr_output);

	wlr_scene_output_commit(scene_output, NULL);

	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	wlr_scene_output_send_frame_done(scene_output, &now);
}

static void output_request_state(struct wl_listener *listener, void *data)
{
	struct klest_output *output = wl_container_of(listener, output, request_state);
	const struct wlr_output_event_request_state *event = data;

	wlr_output_commit_state(output->wlr_output, event->state);
	klest_arrange_output_layers(output);
}

/* wlroots asks for a fresh frame (backend logic, pending screencopy copies):
 * schedule one so the repaint loop keeps running even on an idle output. */
static void output_needs_frame(struct wl_listener *listener, void *data)
{
	struct klest_output *output = wl_container_of(listener, output,
		needs_frame);
	(void)data;
	wlr_output_schedule_frame(output->wlr_output);
}

static void output_destroy(struct wl_listener *listener, void *data)
{
	struct klest_output *output = wl_container_of(listener, output, destroy);
	(void)data;

	klest_layers_output_destroyed(output->server, output->wlr_output);
	wl_list_remove(&output->frame.link);
	wl_list_remove(&output->request_state.link);
	wl_list_remove(&output->needs_frame.link);
	wl_list_remove(&output->destroy.link);
	wl_list_remove(&output->link);
	free(output);
}

static void server_new_output(struct wl_listener *listener, void *data)
{
	struct klest_server *server = wl_container_of(listener, server, new_output);
	struct wlr_output *wlr_output = data;

	if (!wlr_output_init_render(wlr_output, server->allocator, server->renderer)) {
		wlr_log(WLR_ERROR, "failed to initialize output rendering");
		return;
	}

	struct wlr_output_state state;
	wlr_output_state_init(&state);
	wlr_output_state_set_enabled(&state, true);

	struct wlr_output_mode *mode = wlr_output_preferred_mode(wlr_output);
	if (mode != NULL) {
		wlr_output_state_set_mode(&state, mode);
	}

	bool committed = wlr_output_commit_state(wlr_output, &state);
	wlr_output_state_finish(&state);
	if (!committed) {
		wlr_log(WLR_ERROR, "failed to enable output");
		return;
	}

	struct klest_output *output = calloc(1, sizeof(*output));
	if (output == NULL) {
		wlr_log(WLR_ERROR, "failed to allocate output");
		return;
	}
	output->server = server;
	output->wlr_output = wlr_output;
	wlr_output->data = output;

	output->frame.notify = output_frame;
	wl_signal_add(&wlr_output->events.frame, &output->frame);
	output->request_state.notify = output_request_state;
	wl_signal_add(&wlr_output->events.request_state, &output->request_state);
	output->needs_frame.notify = output_needs_frame;
	wl_signal_add(&wlr_output->events.needs_frame, &output->needs_frame);
	output->destroy.notify = output_destroy;
	wl_signal_add(&wlr_output->events.destroy, &output->destroy);

	wl_list_insert(&server->outputs, &output->link);

	struct wlr_output_layout_output *layout_output =
		wlr_output_layout_add_auto(server->output_layout, wlr_output);
	struct wlr_scene_output *scene_output =
		wlr_scene_output_create(server->scene, wlr_output);
	wlr_scene_output_layout_add_output(server->scene_layout, layout_output,
		scene_output);

	klest_arrange_output_layers(output);
}

bool klest_server_init(struct klest_server *server)
{
	wlr_log_init(WLR_INFO, NULL);

	server->display = wl_display_create();
	if (server->display == NULL) {
		wlr_log(WLR_ERROR, "failed to create Wayland display");
		return false;
	}

	struct wl_event_loop *loop = wl_display_get_event_loop(server->display);
	server->termination_signals[0] = wl_event_loop_add_signal(loop, SIGINT,
		terminate_on_signal, server);
	server->termination_signals[1] = wl_event_loop_add_signal(loop, SIGTERM,
		terminate_on_signal, server);
	server->reload_signal = wl_event_loop_add_signal(loop, SIGHUP,
		reload_on_signal, server);
	if (server->termination_signals[0] == NULL ||
			server->termination_signals[1] == NULL ||
			server->reload_signal == NULL) {
		wlr_log(WLR_ERROR, "failed to register signal handlers");
		goto error_display;
	}

	server->backend = wlr_backend_autocreate(loop, NULL);
	if (server->backend == NULL) {
		wlr_log(WLR_ERROR, "failed to create backend");
		goto error_display;
	}

	server->renderer = wlr_renderer_autocreate(server->backend);
	if (server->renderer == NULL) {
		wlr_log(WLR_ERROR, "failed to create renderer");
		goto error_display;
	}
	if (!wlr_renderer_init_wl_display(server->renderer, server->display)) {
		wlr_log(WLR_ERROR, "failed to initialize renderer for Wayland display");
		goto error_display;
	}

	server->allocator = wlr_allocator_autocreate(server->backend, server->renderer);
	if (server->allocator == NULL) {
		wlr_log(WLR_ERROR, "failed to create allocator");
		goto error_display;
	}

	server->compositor = wlr_compositor_create(server->display, 5,
		server->renderer);
	if (server->compositor == NULL) {
		wlr_log(WLR_ERROR, "failed to create Wayland compositor global");
		goto error_display;
	}
	wlr_subcompositor_create(server->display);
	wlr_data_device_manager_create(server->display);
	/* Screenshots: lets capture clients (grim) grab an output frame. */
	wlr_screencopy_manager_v1_create(server->display);

	server->output_layout = wlr_output_layout_create(server->display);
	wl_list_init(&server->outputs);

	server->scene = wlr_scene_create();
	server->scene_layout =
		wlr_scene_attach_output_layout(server->scene, server->output_layout);

	/* Fixed z-order, bottom to top: background < bottom < windows < top <
	 * override-redirect X11 surfaces < overlay (ADR 0009). */
	server->layers.background = wlr_scene_tree_create(&server->scene->tree);
	server->layers.bottom = wlr_scene_tree_create(&server->scene->tree);
	server->toplevel_tree = wlr_scene_tree_create(&server->scene->tree);
	server->layers.top = wlr_scene_tree_create(&server->scene->tree);
	server->unmanaged_tree = wlr_scene_tree_create(&server->scene->tree);
	server->layers.overlay = wlr_scene_tree_create(&server->scene->tree);

	server->new_output.notify = server_new_output;
	wl_signal_add(&server->backend->events.new_output, &server->new_output);

	klest_views_init(server);
	klest_layers_init(server);
	klest_input_init(server);
	if (!klest_workspaces_init(server)) {
		wlr_log(WLR_ERROR, "failed to create workspace protocol global");
		goto error_display;
	}
	const char *defer_xwayland = getenv("KLEST_TEST_XWAYLAND");
	if (defer_xwayland != NULL && strcmp(defer_xwayland, "1") == 0) {
		server->xwayland_pending = true;
	} else {
		(void)klest_server_xwayland_start(server);
	}

	return true;

error_display:
	klest_workspaces_finish(server);
	remove_termination_signals(server);
	if (server->allocator != NULL) {
		wlr_allocator_destroy(server->allocator);
		server->allocator = NULL;
	}
	if (server->renderer != NULL) {
		wlr_renderer_destroy(server->renderer);
		server->renderer = NULL;
	}
	if (server->backend != NULL) {
		wlr_backend_destroy(server->backend);
		server->backend = NULL;
	}
	wl_display_destroy(server->display);
	server->display = NULL;
	return false;
}

bool klest_server_run(struct klest_server *server)
{
	const char *socket = wl_display_add_socket_auto(server->display);
	if (socket == NULL) {
		wlr_log(WLR_ERROR, "failed to create Wayland socket");
		return false;
	}

	if (!wlr_backend_start(server->backend)) {
		wlr_log(WLR_ERROR, "failed to start backend");
		return false;
	}

	setenv("WAYLAND_DISPLAY", socket, true);
	wlr_log(WLR_INFO, "Klest running on WAYLAND_DISPLAY=%s", socket);

	if (server->xwayland == NULL && !server->xwayland_pending) {
		run_configured_startup(server);
	}

	server->event_loop_running = true;
	wl_display_run(server->display);
	server->event_loop_running = false;
	return true;
}

void klest_server_finish(struct klest_server *server)
{
	if (server->display == NULL) {
		return;
	}
	remove_termination_signals(server);
	if (server->xwayland_start_idle != NULL) {
		wl_event_source_remove(server->xwayland_start_idle);
		server->xwayland_start_idle = NULL;
	}
	/* Covers both an armed timer (XWayland still starting) and one that
	 * already fired: the timeout only disarms it, never removes it. */
	if (server->xwayland_ready_timer != NULL) {
		wl_event_source_remove(server->xwayland_ready_timer);
		server->xwayland_ready_timer = NULL;
	}
	if (server->xwayland != NULL) {
		wl_list_remove(&server->xwayland_ready.link);
		wl_list_remove(&server->new_xwayland_surface.link);
		wlr_xwayland_destroy(server->xwayland);
		server->xwayland = NULL;
	}
	wl_display_destroy_clients(server->display);
	klest_workspaces_finish(server);

	wlr_scene_node_destroy(&server->scene->tree.node);
	wlr_xcursor_manager_destroy(server->cursor_mgr);
	wlr_cursor_destroy(server->cursor);
	wlr_allocator_destroy(server->allocator);
	wlr_renderer_destroy(server->renderer);
	wlr_backend_destroy(server->backend);
	wl_display_destroy(server->display);
	server->display = NULL;
}
