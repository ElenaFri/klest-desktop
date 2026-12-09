/*
 * Klest — xdg-shell window ("toplevel") management.
 *
 * Maps client toplevels into the scene graph, tracks focus, and implements
 * interactive move/resize grabs.
 */

#include "view.h"
#include "workspace.h"
#include "placement.h"

#include <stdlib.h>

#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_layer_shell_v1.h>
#include <wlr/types/wlr_output.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/types/wlr_xdg_shell.h>
#include <wlr/util/edges.h>
#include <wlr/util/log.h>
#include <wlr/xwayland.h>

/* A popup only needs to live inside the scene graph; no extra bookkeeping. */
struct klest_popup {
	struct wlr_xdg_popup *xdg_popup;
	struct wl_listener commit;
	struct wl_listener destroy;
};

static struct klest_output *output_at_cursor(struct klest_server *server)
{
	if (server->cursor != NULL) {
		struct wlr_output *wlr_output = wlr_output_layout_output_at(
			server->output_layout, server->cursor->x, server->cursor->y);
		if (wlr_output != NULL && wlr_output->data != NULL) {
			return wlr_output->data;
		}
	}

	if (wl_list_empty(&server->outputs)) {
		return NULL;
	}
	struct klest_output *output =
		wl_container_of(server->outputs.next, output, link);
	return output;
}

static void place_toplevel_in_usable_area(struct klest_toplevel *toplevel)
{
	struct klest_output *output = output_at_cursor(toplevel->server);
	if (output == NULL) {
		return;
	}

	struct wlr_box geometry;
	wlr_xdg_surface_get_geometry(toplevel->xdg_toplevel->base, &geometry);
	int scene_x;
	int scene_y;
	if (klest_window_initial_position(&output->usable_area, &geometry,
			&scene_x, &scene_y)) {
		wlr_scene_node_set_position(&toplevel->scene_tree->node,
			scene_x, scene_y);
	}
}

static void set_xdg_toplevel_activated(struct klest_toplevel *toplevel,
	bool activated)
{
	wlr_xdg_toplevel_set_activated(toplevel->xdg_toplevel, activated);
}

static struct klest_toplevel *toplevel_for_surface(struct klest_server *server,
	struct wlr_surface *surface)
{
	if (surface == NULL) {
		return NULL;
	}
	struct wlr_surface *root = wlr_surface_get_root_surface(surface);
	struct klest_toplevel *toplevel;
	wl_list_for_each(toplevel, &server->toplevels, link) {
		if (toplevel->surface == root) {
			return toplevel;
		}
	}
	return NULL;
}

void klest_focus_toplevel(struct klest_toplevel *toplevel)
{
	if (toplevel == NULL || toplevel->minimized || !toplevel->mapped ||
			toplevel->workspace != toplevel->server->workspaces.active) {
		return;
	}

	struct klest_server *server = toplevel->server;
	struct wlr_seat *seat = server->seat;
	struct wlr_surface *prev_surface = seat->keyboard_state.focused_surface;
	struct wlr_surface *surface = toplevel->surface;

	if (prev_surface == surface) {
		return;
	}

	struct klest_toplevel *prev = toplevel_for_surface(server, prev_surface);
	if (prev != NULL && prev->set_activated != NULL) {
		prev->set_activated(prev, false);
	}

	wlr_scene_node_raise_to_top(&toplevel->scene_tree->node);
	wl_list_remove(&toplevel->link);
	wl_list_insert(&server->toplevels, &toplevel->link);
	if (toplevel->set_activated != NULL) {
		toplevel->set_activated(toplevel, true);
	}

	struct wlr_keyboard *keyboard = wlr_seat_get_keyboard(seat);
	if (keyboard != NULL) {
		wlr_seat_keyboard_notify_enter(seat, surface, keyboard->keycodes,
			keyboard->num_keycodes, &keyboard->modifiers);
	}
	klest_workspace_focus_changed(server);
}

static bool toplevel_is_focused(const struct klest_toplevel *toplevel)
{
	struct wlr_surface *focused = toplevel->server->seat->keyboard_state.focused_surface;
	return focused != NULL && wlr_surface_get_root_surface(focused) ==
		toplevel->surface;
}

static void focus_next_toplevel(struct klest_server *server,
	const struct klest_toplevel *excluded)
{
	struct klest_toplevel *toplevel;
	wl_list_for_each(toplevel, &server->toplevels, link) {
		if (toplevel != excluded && !toplevel->minimized &&
				toplevel->workspace == server->workspaces.active) {
			klest_focus_toplevel(toplevel);
			return;
		}
	}
	wlr_seat_keyboard_notify_clear_focus(server->seat);
}

void klest_toplevel_set_minimized(struct klest_toplevel *toplevel, bool minimized)
{
	if (toplevel->minimized == minimized) {
		return;
	}
	struct klest_server *server = toplevel->server;
	bool was_focused = toplevel_is_focused(toplevel);
	if (minimized && was_focused) {
		if (toplevel->set_activated != NULL) {
			toplevel->set_activated(toplevel, false);
		}
		wlr_seat_keyboard_notify_clear_focus(server->seat);
		wlr_seat_pointer_clear_focus(server->seat);
	}
	toplevel->minimized = minimized;
	if (toplevel->xwayland_surface != NULL) {
		/* Keep the ICCCM/EWMH state in sync so X11 clients see it. */
		wlr_xwayland_surface_set_minimized(toplevel->xwayland_surface,
			minimized);
	}
	bool visible = toplevel->mapped && !minimized &&
		toplevel->workspace == server->workspaces.active;
	wlr_scene_node_set_enabled(&toplevel->scene_tree->node, visible);
	if (minimized && was_focused) {
		focus_next_toplevel(server, toplevel);
	}
	klest_workspace_toplevel_changed(toplevel);
	klest_workspace_focus_changed(server);
}

static struct klest_output *output_for_toplevel(struct klest_toplevel *toplevel,
	const struct wlr_box *geometry)
{
	struct klest_server *server = toplevel->server;
	double center_x = toplevel->scene_tree->node.x + geometry->x +
		geometry->width / 2.0;
	double center_y = toplevel->scene_tree->node.y + geometry->y +
		geometry->height / 2.0;
	struct wlr_output *wlr_output = wlr_output_layout_output_at(
		server->output_layout, center_x, center_y);
	if (wlr_output != NULL && wlr_output->data != NULL) {
		return wlr_output->data;
	}
	return output_at_cursor(server);
}

/* Same output lookup for X11 windows, whose scene node sits at the surface
 * position (no geometry offset). */
static struct klest_output *xwayland_output_for_toplevel(
	struct klest_toplevel *toplevel)
{
	struct wlr_xwayland_surface *xsurface = toplevel->xwayland_surface;
	struct wlr_output *wlr_output = wlr_output_layout_output_at(
		toplevel->server->output_layout,
		xsurface->x + xsurface->width / 2.0,
		xsurface->y + xsurface->height / 2.0);
	if (wlr_output != NULL && wlr_output->data != NULL) {
		return wlr_output->data;
	}
	return output_at_cursor(toplevel->server);
}

/* Maximizes an X11 window by configuring it to the output's usable area and
 * keeping the EWMH hints in sync; restoring gives back the saved geometry. */
static void xwayland_set_maximized(struct klest_toplevel *toplevel,
	bool maximized)
{
	struct wlr_xwayland_surface *xsurface = toplevel->xwayland_surface;
	bool changed = toplevel->maximized != maximized;
	const struct wlr_box *target = NULL;
	struct wlr_box usable = {0};

	if (changed && maximized) {
		toplevel->restore_geometry = (struct wlr_box){
			.x = xsurface->x, .y = xsurface->y,
			.width = xsurface->width, .height = xsurface->height,
		};
		toplevel->restore_geometry_valid = true;
		struct klest_output *output = xwayland_output_for_toplevel(toplevel);
		if (output != NULL) {
			usable = output->usable_area;
			target = &usable;
		}
	} else if (changed && toplevel->restore_geometry_valid) {
		toplevel->restore_geometry_valid = false;
		target = &toplevel->restore_geometry;
	}

	if (target != NULL) {
		wlr_xwayland_surface_configure(xsurface, target->x, target->y,
			target->width, target->height);
		wlr_scene_node_set_position(&toplevel->scene_tree->node,
			target->x, target->y);
	}
	wlr_xwayland_surface_set_maximized(xsurface, maximized);
	toplevel->maximized = maximized;
	if (toplevel->mapped) {
		klest_workspace_toplevel_changed(toplevel);
	}
}

/* Aligns a maximized toplevel's visible geometry with the output's usable area
 * (i.e. just below reserved panels). Called on every commit while maximized, so
 * the window stays flush even after the client changes its geometry offset in
 * response to the maximized size (e.g. CSD clients adjusting their margins). */
static void snap_maximized_to_usable_area(struct klest_toplevel *toplevel)
{
	struct wlr_box geometry;
	wlr_xdg_surface_get_geometry(toplevel->xdg_toplevel->base, &geometry);
	struct klest_output *output = output_for_toplevel(toplevel, &geometry);
	if (output == NULL) {
		return;
	}
	/* The scene node origin is the window's geometry top-left (see
	 * wlr_scene_xdg_surface_create), so place it straight at the usable area
	 * without re-applying the geometry offset. */
	wlr_scene_node_set_position(&toplevel->scene_tree->node,
		output->usable_area.x, output->usable_area.y);
}

void klest_toplevel_set_maximized(struct klest_toplevel *toplevel, bool maximized)
{
	if (toplevel->xwayland_surface != NULL) {
		xwayland_set_maximized(toplevel, maximized);
		return;
	}
	struct wlr_xdg_toplevel *xdg_toplevel = toplevel->xdg_toplevel;
	bool changed = toplevel->maximized != maximized;
	struct wlr_box geometry;
	wlr_xdg_surface_get_geometry(xdg_toplevel->base, &geometry);

	if (changed && maximized) {
		toplevel->restore_geometry = (struct wlr_box){
			.x = toplevel->scene_tree->node.x,
			.y = toplevel->scene_tree->node.y,
			.width = geometry.width,
			.height = geometry.height,
		};
		toplevel->restore_geometry_valid = true;
		struct klest_output *output = output_for_toplevel(toplevel, &geometry);
		if (output != NULL) {
			wlr_scene_node_set_position(&toplevel->scene_tree->node,
				output->usable_area.x, output->usable_area.y);
			wlr_xdg_toplevel_set_size(xdg_toplevel,
				output->usable_area.width, output->usable_area.height);
		}
	} else if (changed && toplevel->restore_geometry_valid) {
		wlr_scene_node_set_position(&toplevel->scene_tree->node,
			toplevel->restore_geometry.x, toplevel->restore_geometry.y);
		wlr_xdg_toplevel_set_size(xdg_toplevel,
			toplevel->restore_geometry.width, toplevel->restore_geometry.height);
		toplevel->restore_geometry_valid = false;
	}

	toplevel->maximized = maximized;
	wlr_xdg_toplevel_set_maximized(xdg_toplevel, maximized);
	if (toplevel->mapped) {
		klest_workspace_toplevel_changed(toplevel);
	}
}

void klest_toplevel_toggle_maximized(struct klest_toplevel *toplevel)
{
	klest_toplevel_set_maximized(toplevel, !toplevel->maximized);
}

struct klest_toplevel *klest_toplevel_at(struct klest_server *server,
	double lx, double ly, struct wlr_surface **surface, double *sx, double *sy)
{
	struct wlr_scene_node *node =
		wlr_scene_node_at(&server->scene->tree.node, lx, ly, sx, sy);
	if (node == NULL || node->type != WLR_SCENE_NODE_BUFFER) {
		return NULL;
	}

	struct wlr_scene_buffer *scene_buffer = wlr_scene_buffer_from_node(node);
	struct wlr_scene_surface *scene_surface =
		wlr_scene_surface_try_from_buffer(scene_buffer);
	if (scene_surface == NULL) {
		return NULL;
	}
	*surface = scene_surface->surface;

	/* Walk up to the toplevel's scene tree, which carries a back-pointer. */
	struct wlr_scene_tree *tree = node->parent;
	while (tree != NULL && tree->node.data == NULL) {
		tree = tree->node.parent;
	}
	return tree != NULL ? tree->node.data : NULL;
}

void klest_reset_cursor_mode(struct klest_server *server)
{
	server->cursor_mode = KLEST_CURSOR_PASSTHROUGH;
	server->grabbed_toplevel = NULL;
}

/* The geometry box a resize grab operates on, relative to the scene node.
 * XDG windows offset their buffer by the window geometry; X11 windows have
 * no such offset — the surface simply is the window. */
static void toplevel_grab_geometry(const struct klest_toplevel *toplevel,
	struct wlr_box *geo_box)
{
	if (toplevel->xwayland_surface != NULL) {
		*geo_box = (struct wlr_box){
			.x = 0, .y = 0,
			.width = toplevel->xwayland_surface->width,
			.height = toplevel->xwayland_surface->height,
		};
		return;
	}
	wlr_xdg_surface_get_geometry(toplevel->xdg_toplevel->base, geo_box);
}

void klest_process_cursor_move(struct klest_server *server)
{
	struct klest_toplevel *toplevel = server->grabbed_toplevel;
	int x = server->cursor->x - server->grab_x;
	int y = server->cursor->y - server->grab_y;
	wlr_scene_node_set_position(&toplevel->scene_tree->node, x, y);
	if (toplevel->xwayland_surface != NULL) {
		/* The WM owns X11 window positions: keep the client's idea of
		 * its own geometry in sync, like every X window manager does. */
		wlr_xwayland_surface_configure(toplevel->xwayland_surface, x, y,
			toplevel->xwayland_surface->width,
			toplevel->xwayland_surface->height);
	}
}

void klest_process_cursor_resize(struct klest_server *server)
{
	struct klest_toplevel *toplevel = server->grabbed_toplevel;
	double border_x = server->cursor->x - server->grab_x;
	double border_y = server->cursor->y - server->grab_y;

	int new_left = server->grab_geobox.x;
	int new_right = server->grab_geobox.x + server->grab_geobox.width;
	int new_top = server->grab_geobox.y;
	int new_bottom = server->grab_geobox.y + server->grab_geobox.height;

	if (server->resize_edges & WLR_EDGE_TOP) {
		new_top = border_y;
		if (new_top >= new_bottom) {
			new_top = new_bottom - 1;
		}
	} else if (server->resize_edges & WLR_EDGE_BOTTOM) {
		new_bottom = border_y;
		if (new_bottom <= new_top) {
			new_bottom = new_top + 1;
		}
	}
	if (server->resize_edges & WLR_EDGE_LEFT) {
		new_left = border_x;
		if (new_left >= new_right) {
			new_left = new_right - 1;
		}
	} else if (server->resize_edges & WLR_EDGE_RIGHT) {
		new_right = border_x;
		if (new_right <= new_left) {
			new_right = new_left + 1;
		}
	}

	struct wlr_box geo_box;
	toplevel_grab_geometry(toplevel, &geo_box);
	wlr_scene_node_set_position(&toplevel->scene_tree->node,
		new_left - geo_box.x, new_top - geo_box.y);

	if (toplevel->xwayland_surface != NULL) {
		/* X11 clients resize through the WM: grant the new geometry directly. */
		wlr_xwayland_surface_configure(toplevel->xwayland_surface, new_left,
			new_top, new_right - new_left, new_bottom - new_top);
		return;
	}
	wlr_xdg_toplevel_set_size(toplevel->xdg_toplevel,
		new_right - new_left, new_bottom - new_top);
}

void klest_begin_interactive(struct klest_toplevel *toplevel,
	enum klest_cursor_mode mode, uint32_t edges)
{
	struct klest_server *server = toplevel->server;
	struct wlr_surface *focused =
		server->seat->pointer_state.focused_surface;

	/* Deny the grab request if the toplevel is not actually focused. */
	if (focused == NULL || toplevel->surface !=
				wlr_surface_get_root_surface(focused)) {
		return;
	}

	server->grabbed_toplevel = toplevel;
	server->cursor_mode = mode;

	if (mode == KLEST_CURSOR_MOVE) {
		server->grab_x = server->cursor->x - toplevel->scene_tree->node.x;
		server->grab_y = server->cursor->y - toplevel->scene_tree->node.y;
	} else {
		struct wlr_box geo_box;
		toplevel_grab_geometry(toplevel, &geo_box);

		double border_x = (toplevel->scene_tree->node.x + geo_box.x) +
			((edges & WLR_EDGE_RIGHT) ? geo_box.width : 0);
		double border_y = (toplevel->scene_tree->node.y + geo_box.y) +
			((edges & WLR_EDGE_BOTTOM) ? geo_box.height : 0);
		server->grab_x = server->cursor->x - border_x;
		server->grab_y = server->cursor->y - border_y;

		server->grab_geobox = geo_box;
		server->grab_geobox.x += toplevel->scene_tree->node.x;
		server->grab_geobox.y += toplevel->scene_tree->node.y;
		server->resize_edges = edges;
	}
}

static void xdg_toplevel_map(struct wl_listener *listener, void *data)
{
	struct klest_toplevel *toplevel = wl_container_of(listener, toplevel, map);
	(void)data;

	wl_list_insert(&toplevel->server->toplevels, &toplevel->link);
	toplevel->mapped = true;
	bool visible = !toplevel->minimized && toplevel->workspace ==
		toplevel->server->workspaces.active;
	wlr_scene_node_set_enabled(&toplevel->scene_tree->node, visible);
	if (visible) {
		place_toplevel_in_usable_area(toplevel);
		klest_focus_toplevel(toplevel);
	}
	klest_workspace_toplevel_mapped(toplevel);
}

static void xdg_toplevel_unmap(struct wl_listener *listener, void *data)
{
	struct klest_toplevel *toplevel = wl_container_of(listener, toplevel, unmap);
	(void)data;

	if (toplevel == toplevel->server->grabbed_toplevel) {
		klest_reset_cursor_mode(toplevel->server);
	}
	if (toplevel->mapped) {
		klest_workspace_toplevel_unmapped(toplevel);
		toplevel->mapped = false;
		wl_list_remove(&toplevel->link);
	}
}

static void xdg_toplevel_commit(struct wl_listener *listener, void *data)
{
	struct klest_toplevel *toplevel = wl_container_of(listener, toplevel, commit);
	(void)data;

	/* On the first commit, let the client pick its own size. */
	if (toplevel->xdg_toplevel->base->initial_commit) {
		wlr_xdg_toplevel_set_size(toplevel->xdg_toplevel, 0, 0);
	}

	/* Keep a maximized window flush against the usable area: the client may
	 * commit a different geometry offset once it applies the maximized size. */
	if (toplevel->maximized) {
		snap_maximized_to_usable_area(toplevel);
	}
}

static void xdg_toplevel_destroy(struct wl_listener *listener, void *data)
{
	struct klest_toplevel *toplevel = wl_container_of(listener, toplevel, destroy);
	(void)data;

	wl_list_remove(&toplevel->map.link);
	wl_list_remove(&toplevel->unmap.link);
	wl_list_remove(&toplevel->commit.link);
	wl_list_remove(&toplevel->destroy.link);
	wl_list_remove(&toplevel->request_move.link);
	wl_list_remove(&toplevel->request_resize.link);
	wl_list_remove(&toplevel->request_maximize.link);
	wl_list_remove(&toplevel->request_minimize.link);
	wl_list_remove(&toplevel->request_fullscreen.link);
	wl_list_remove(&toplevel->set_title.link);
	free(toplevel);
}

static void xdg_toplevel_request_move(struct wl_listener *listener, void *data)
{
	struct klest_toplevel *toplevel =
		wl_container_of(listener, toplevel, request_move);
	(void)data;
	klest_begin_interactive(toplevel, KLEST_CURSOR_MOVE, 0);
}

static void xdg_toplevel_request_resize(struct wl_listener *listener, void *data)
{
	struct klest_toplevel *toplevel =
		wl_container_of(listener, toplevel, request_resize);
	struct wlr_xdg_toplevel_resize_event *event = data;
	klest_begin_interactive(toplevel, KLEST_CURSOR_RESIZE, event->edges);
}

static void xdg_toplevel_request_maximize(struct wl_listener *listener, void *data)
{
	struct klest_toplevel *toplevel =
		wl_container_of(listener, toplevel, request_maximize);
	(void)data;
	klest_toplevel_set_maximized(toplevel,
		toplevel->xdg_toplevel->requested.maximized);
}

static void xdg_toplevel_request_minimize(struct wl_listener *listener,
	void *data)
{
	struct klest_toplevel *toplevel =
		wl_container_of(listener, toplevel, request_minimize);
	(void)data;
	klest_toplevel_set_minimized(toplevel, true);
}

static void xdg_toplevel_set_title(struct wl_listener *listener, void *data)
{
	struct klest_toplevel *toplevel =
		wl_container_of(listener, toplevel, set_title);
	(void)data;
	toplevel->title = toplevel->xdg_toplevel->title;
	klest_workspace_toplevel_changed(toplevel);
}

static void xdg_toplevel_request_fullscreen(struct wl_listener *listener, void *data)
{
	struct klest_toplevel *toplevel =
		wl_container_of(listener, toplevel, request_fullscreen);
	(void)data;
	if (toplevel->xdg_toplevel->base->initialized) {
		wlr_xdg_surface_schedule_configure(toplevel->xdg_toplevel->base);
	}
}

static void server_new_xdg_toplevel(struct wl_listener *listener, void *data)
{
	struct klest_server *server =
		wl_container_of(listener, server, new_xdg_toplevel);
	struct wlr_xdg_toplevel *xdg_toplevel = data;

	struct klest_toplevel *toplevel = calloc(1, sizeof(*toplevel));
	if (toplevel == NULL) {
		return;
	}
	toplevel->server = server;
	toplevel->surface = xdg_toplevel->base->surface;
	toplevel->title = xdg_toplevel->title;
	toplevel->set_activated = set_xdg_toplevel_activated;
	toplevel->xdg_toplevel = xdg_toplevel;
	toplevel->id = wl_display_next_serial(server->display);
	toplevel->workspace = server->workspaces.active;
	toplevel->scene_tree = wlr_scene_xdg_surface_create(
		server->toplevel_tree, xdg_toplevel->base);
	toplevel->scene_tree->node.data = toplevel;
	xdg_toplevel->base->data = toplevel->scene_tree;

	toplevel->map.notify = xdg_toplevel_map;
	wl_signal_add(&xdg_toplevel->base->surface->events.map, &toplevel->map);
	toplevel->unmap.notify = xdg_toplevel_unmap;
	wl_signal_add(&xdg_toplevel->base->surface->events.unmap, &toplevel->unmap);
	toplevel->commit.notify = xdg_toplevel_commit;
	wl_signal_add(&xdg_toplevel->base->surface->events.commit, &toplevel->commit);
	toplevel->destroy.notify = xdg_toplevel_destroy;
	wl_signal_add(&xdg_toplevel->events.destroy, &toplevel->destroy);
	toplevel->request_move.notify = xdg_toplevel_request_move;
	wl_signal_add(&xdg_toplevel->events.request_move, &toplevel->request_move);
	toplevel->request_resize.notify = xdg_toplevel_request_resize;
	wl_signal_add(&xdg_toplevel->events.request_resize, &toplevel->request_resize);
	toplevel->request_maximize.notify = xdg_toplevel_request_maximize;
	wl_signal_add(&xdg_toplevel->events.request_maximize,
		&toplevel->request_maximize);
	toplevel->request_minimize.notify = xdg_toplevel_request_minimize;
	wl_signal_add(&xdg_toplevel->events.request_minimize,
		&toplevel->request_minimize);
	toplevel->set_title.notify = xdg_toplevel_set_title;
	wl_signal_add(&xdg_toplevel->events.set_title, &toplevel->set_title);
	toplevel->request_fullscreen.notify = xdg_toplevel_request_fullscreen;
	wl_signal_add(&xdg_toplevel->events.request_fullscreen,
		&toplevel->request_fullscreen);
}

static void set_xwayland_toplevel_activated(struct klest_toplevel *toplevel,
	bool activated)
{
	wlr_xwayland_surface_activate(toplevel->xwayland_surface, activated);
}


static void xwayland_scene_tree_destroyed(struct wl_listener *listener,
	void *data)
{
	struct klest_toplevel *toplevel = wl_container_of(listener, toplevel,
		scene_tree_destroy);
	(void)data;

	wl_list_remove(&listener->link);
	wl_list_init(&listener->link);
	toplevel->scene_tree = NULL;
}

static void xwayland_toplevel_map(struct wl_listener *listener, void *data)
{
	struct klest_toplevel *toplevel = wl_container_of(listener, toplevel, map);
	(void)data;

	if (toplevel->scene_tree == NULL || toplevel->mapped) {
		return;
	}
	wl_list_insert(&toplevel->server->toplevels, &toplevel->link);
	toplevel->mapped = true;
	bool visible = !toplevel->minimized && toplevel->workspace ==
		toplevel->server->workspaces.active;
	wlr_scene_node_set_enabled(&toplevel->scene_tree->node, visible);
	if (visible) {
		wlr_scene_node_set_position(&toplevel->scene_tree->node,
			toplevel->xwayland_surface->x, toplevel->xwayland_surface->y);
		klest_focus_toplevel(toplevel);
	}
	klest_workspace_toplevel_mapped(toplevel);
}

static void xwayland_toplevel_unmap(struct wl_listener *listener, void *data)
{
	struct klest_toplevel *toplevel = wl_container_of(listener, toplevel, unmap);
	(void)data;

	if (!toplevel->mapped) {
		return;
	}
	if (toplevel == toplevel->server->grabbed_toplevel) {
		klest_reset_cursor_mode(toplevel->server);
	}
	klest_workspace_toplevel_unmapped(toplevel);
	toplevel->mapped = false;
	wl_list_remove(&toplevel->link);
}

static void xwayland_toplevel_associate(struct wl_listener *listener,
	void *data)
{
	struct klest_toplevel *toplevel = wl_container_of(listener, toplevel,
		associate);
	struct wlr_xwayland_surface *xsurface = toplevel->xwayland_surface;
	(void)data;

	if (xsurface->surface == NULL || toplevel->scene_tree != NULL) {
		return;
	}
	toplevel->surface = xsurface->surface;
	toplevel->scene_tree = wlr_scene_subsurface_tree_create(
		toplevel->server->toplevel_tree, xsurface->surface);
	if (toplevel->scene_tree == NULL) {
		toplevel->surface = NULL;
		wlr_log(WLR_ERROR, "failed to create XWayland scene tree");
		return;
	}
	toplevel->scene_tree->node.data = toplevel;
	toplevel->scene_tree_destroy.notify = xwayland_scene_tree_destroyed;
	wl_signal_add(&toplevel->scene_tree->node.events.destroy,
		&toplevel->scene_tree_destroy);
	wlr_scene_node_set_enabled(&toplevel->scene_tree->node, false);
	toplevel->map.notify = xwayland_toplevel_map;
	wl_signal_add(&xsurface->surface->events.map, &toplevel->map);
	toplevel->unmap.notify = xwayland_toplevel_unmap;
	wl_signal_add(&xsurface->surface->events.unmap, &toplevel->unmap);
	if (xsurface->surface->mapped) {
		xwayland_toplevel_map(&toplevel->map, NULL);
	}
}

static void xwayland_toplevel_dissociate(struct wl_listener *listener,
	void *data)
{
	struct klest_toplevel *toplevel = wl_container_of(listener, toplevel,
		dissociate);
	(void)data;

	if (toplevel->mapped) {
		xwayland_toplevel_unmap(&toplevel->unmap, NULL);
	}
	if (toplevel->surface != NULL) {
		wl_list_remove(&toplevel->map.link);
		wl_list_remove(&toplevel->unmap.link);
	}
	if (toplevel->scene_tree != NULL) {
		wlr_scene_node_destroy(&toplevel->scene_tree->node);
		toplevel->scene_tree = NULL;
	}
	toplevel->surface = NULL;
}

static void xwayland_toplevel_set_title(struct wl_listener *listener,
	void *data)
{
	struct klest_toplevel *toplevel = wl_container_of(listener, toplevel,
		set_title);
	(void)data;

	toplevel->title = toplevel->xwayland_surface->title;
	klest_workspace_toplevel_changed(toplevel);
}

static void xwayland_toplevel_request_configure(struct wl_listener *listener,
	void *data)
{
	struct klest_toplevel *toplevel = wl_container_of(listener, toplevel,
		request_configure);
	const struct wlr_xwayland_surface_configure_event *event = data;
	wlr_xwayland_surface_configure(toplevel->xwayland_surface, event->x,
		event->y, event->width, event->height);
	/* The scene node must follow the granted geometry: wlroots updates
	 * xsurface->x/y here and never re-emits set_geometry for the matching
	 * ConfigureNotify, so this is the only moment the position changes. */
	if (toplevel->mapped && !toplevel->maximized &&
			toplevel->scene_tree != NULL) {
		wlr_scene_node_set_position(&toplevel->scene_tree->node, event->x,
			event->y);
	}
}

static void xwayland_toplevel_request_activate(struct wl_listener *listener,
	void *data)
{
	struct klest_toplevel *toplevel = wl_container_of(listener, toplevel,
		request_activate);
	(void)data;
	klest_focus_toplevel(toplevel);
}

/* WM_CHANGE_STATE from the X11 client (taskbar or app minimizing itself). */
static void xwayland_toplevel_request_minimize(struct wl_listener *listener,
	void *data)
{
	struct klest_toplevel *toplevel = wl_container_of(listener, toplevel,
		request_minimize);
	const struct wlr_xwayland_minimize_event *event = data;
	klest_toplevel_set_minimized(toplevel, event->minimize);
}

/* _NET_WM_STATE maximize: the request carries no target state, it is a
 * toggle (exactly what the workspace protocol exposes). */
static void xwayland_toplevel_request_maximize(struct wl_listener *listener,
	void *data)
{
	struct klest_toplevel *toplevel = wl_container_of(listener, toplevel,
		request_maximize);
	(void)data;
	klest_toplevel_toggle_maximized(toplevel);
}

/* _NET_WM_MOVERESIZE: the X11 client starts a grab (title-bar drag), the
 * same interactive move/resize the XDG shell requests drive. */
static void xwayland_toplevel_request_move(struct wl_listener *listener,
	void *data)
{
	struct klest_toplevel *toplevel = wl_container_of(listener, toplevel,
		request_move);
	(void)data;
	klest_begin_interactive(toplevel, KLEST_CURSOR_MOVE, 0);
}

static void xwayland_toplevel_request_resize(struct wl_listener *listener,
	void *data)
{
	struct klest_toplevel *toplevel = wl_container_of(listener, toplevel,
		request_resize);
	const struct wlr_xwayland_resize_event *event = data;
	klest_begin_interactive(toplevel, KLEST_CURSOR_RESIZE, event->edges);
}

static void xwayland_toplevel_destroy(struct wl_listener *listener, void *data)
{
	struct klest_toplevel *toplevel = wl_container_of(listener, toplevel,
		destroy);
	(void)data;

	if (toplevel->mapped) {
		xwayland_toplevel_unmap(&toplevel->unmap, NULL);
	}
	if (toplevel->surface != NULL) {
		wl_list_remove(&toplevel->map.link);
		wl_list_remove(&toplevel->unmap.link);
	}
	if (toplevel->scene_tree != NULL) {
		wlr_scene_node_destroy(&toplevel->scene_tree->node);
	}
	wl_list_remove(&toplevel->destroy.link);
	wl_list_remove(&toplevel->set_title.link);
	wl_list_remove(&toplevel->associate.link);
	wl_list_remove(&toplevel->dissociate.link);
	wl_list_remove(&toplevel->request_configure.link);
	wl_list_remove(&toplevel->request_activate.link);
	wl_list_remove(&toplevel->request_minimize.link);
	wl_list_remove(&toplevel->request_maximize.link);
	wl_list_remove(&toplevel->request_move.link);
	wl_list_remove(&toplevel->request_resize.link);
	toplevel->xwayland_surface->data = NULL;
	free(toplevel);
}

/* Override-redirect X11 surfaces (menus, tooltips) are not application
 * windows: they position themselves and must simply appear above regular
 * windows, without ever entering the toplevel or workspace bookkeeping. */
struct klest_unmanaged {
	struct klest_server *server;
	struct wlr_xwayland_surface *xsurface;
	struct wlr_scene_tree *scene_tree;
	struct wl_listener associate;
	struct wl_listener dissociate;
	struct wl_listener map;
	struct wl_listener unmap;
	struct wl_listener set_geometry;
	struct wl_listener destroy;
	struct wl_listener scene_tree_destroy;
};

static void unmanaged_scene_tree_destroyed(struct wl_listener *listener,
	void *data)
{
	struct klest_unmanaged *unmanaged = wl_container_of(listener, unmanaged,
		scene_tree_destroy);
	(void)data;

	wl_list_remove(&listener->link);
	wl_list_init(&listener->link);
	unmanaged->scene_tree = NULL;
}

static void unmanaged_map(struct wl_listener *listener, void *data)
{
	struct klest_unmanaged *unmanaged =
		wl_container_of(listener, unmanaged, map);
	(void)data;

	if (unmanaged->scene_tree != NULL) {
		wlr_scene_node_set_enabled(&unmanaged->scene_tree->node, true);
	}
}

static void unmanaged_unmap(struct wl_listener *listener, void *data)
{
	struct klest_unmanaged *unmanaged =
		wl_container_of(listener, unmanaged, unmap);
	(void)data;

	if (unmanaged->scene_tree != NULL) {
		wlr_scene_node_set_enabled(&unmanaged->scene_tree->node, false);
	}
}

static void unmanaged_set_geometry(struct wl_listener *listener, void *data)
{
	struct klest_unmanaged *unmanaged =
		wl_container_of(listener, unmanaged, set_geometry);
	(void)data;

	if (unmanaged->scene_tree != NULL) {
		wlr_scene_node_set_position(&unmanaged->scene_tree->node,
			unmanaged->xsurface->x, unmanaged->xsurface->y);
	}
}

static void unmanaged_associate(struct wl_listener *listener, void *data)
{
	struct klest_unmanaged *unmanaged =
		wl_container_of(listener, unmanaged, associate);
	struct wlr_xwayland_surface *xsurface = unmanaged->xsurface;
	(void)data;

	if (xsurface->surface == NULL || unmanaged->scene_tree != NULL) {
		return;
	}
	unmanaged->scene_tree = wlr_scene_subsurface_tree_create(
		unmanaged->server->unmanaged_tree, xsurface->surface);
	if (unmanaged->scene_tree == NULL) {
		wlr_log(WLR_ERROR, "failed to create override-redirect scene tree");
		return;
	}
	unmanaged->scene_tree_destroy.notify = unmanaged_scene_tree_destroyed;
	wl_signal_add(&unmanaged->scene_tree->node.events.destroy,
		&unmanaged->scene_tree_destroy);
	wlr_scene_node_set_position(&unmanaged->scene_tree->node, xsurface->x,
		xsurface->y);
	wlr_scene_node_set_enabled(&unmanaged->scene_tree->node,
		xsurface->surface->mapped);
	unmanaged->map.notify = unmanaged_map;
	wl_signal_add(&xsurface->surface->events.map, &unmanaged->map);
	unmanaged->unmap.notify = unmanaged_unmap;
	wl_signal_add(&xsurface->surface->events.unmap, &unmanaged->unmap);
	if (xsurface->surface->mapped) {
		unmanaged_map(&unmanaged->map, NULL);
	}
}

static void unmanaged_dissociate(struct wl_listener *listener, void *data)
{
	struct klest_unmanaged *unmanaged =
		wl_container_of(listener, unmanaged, dissociate);
	(void)data;

	if (unmanaged->xsurface->surface != NULL) {
		wl_list_remove(&unmanaged->map.link);
		wl_list_remove(&unmanaged->unmap.link);
	}
	if (unmanaged->scene_tree != NULL) {
		wlr_scene_node_destroy(&unmanaged->scene_tree->node);
		unmanaged->scene_tree = NULL;
	}
}

static void unmanaged_destroy(struct wl_listener *listener, void *data)
{
	struct klest_unmanaged *unmanaged =
		wl_container_of(listener, unmanaged, destroy);
	(void)data;

	if (unmanaged->scene_tree != NULL) {
		wlr_scene_node_destroy(&unmanaged->scene_tree->node);
	}
	if (unmanaged->xsurface->surface != NULL) {
		wl_list_remove(&unmanaged->map.link);
		wl_list_remove(&unmanaged->unmap.link);
	}
	wl_list_remove(&unmanaged->destroy.link);
	wl_list_remove(&unmanaged->associate.link);
	wl_list_remove(&unmanaged->dissociate.link);
	wl_list_remove(&unmanaged->set_geometry.link);
	free(unmanaged);
}

static void klest_unmanaged_create(struct klest_server *server,
	struct wlr_xwayland_surface *xsurface)
{
	struct klest_unmanaged *unmanaged = calloc(1, sizeof(*unmanaged));
	if (unmanaged == NULL) {
		return;
	}
	unmanaged->server = server;
	unmanaged->xsurface = xsurface;

	unmanaged->associate.notify = unmanaged_associate;
	wl_signal_add(&xsurface->events.associate, &unmanaged->associate);
	unmanaged->dissociate.notify = unmanaged_dissociate;
	wl_signal_add(&xsurface->events.dissociate, &unmanaged->dissociate);
	unmanaged->set_geometry.notify = unmanaged_set_geometry;
	wl_signal_add(&xsurface->events.set_geometry, &unmanaged->set_geometry);
	unmanaged->destroy.notify = unmanaged_destroy;
	wl_signal_add(&xsurface->events.destroy, &unmanaged->destroy);
	if (xsurface->surface != NULL) {
		unmanaged_associate(&unmanaged->associate, NULL);
	}
}

static void server_new_xwayland_surface(struct wl_listener *listener,
	void *data)
{
	struct klest_server *server = wl_container_of(listener, server,
		new_xwayland_surface);
	struct wlr_xwayland_surface *xsurface = data;

	/* Transient windows (WM_TRANSIENT_FOR dialogs) are regular application
	 * toplevels. Override-redirect surfaces (menus, tooltips) bypass window
	 * management: render them, but never track them as toplevels. */
	if (xsurface->override_redirect) {
		klest_unmanaged_create(server, xsurface);
		return;
	}
	struct klest_toplevel *toplevel = calloc(1, sizeof(*toplevel));
	if (toplevel == NULL) {
		return;
	}
	toplevel->server = server;
	toplevel->xwayland_surface = xsurface;
	toplevel->title = xsurface->title;
	toplevel->set_activated = set_xwayland_toplevel_activated;
	toplevel->id = wl_display_next_serial(server->display);
	toplevel->workspace = server->workspaces.active;
	xsurface->data = toplevel;

	toplevel->associate.notify = xwayland_toplevel_associate;
	wl_signal_add(&xsurface->events.associate, &toplevel->associate);
	toplevel->dissociate.notify = xwayland_toplevel_dissociate;
	wl_signal_add(&xsurface->events.dissociate, &toplevel->dissociate);
	toplevel->destroy.notify = xwayland_toplevel_destroy;
	wl_signal_add(&xsurface->events.destroy, &toplevel->destroy);
	toplevel->set_title.notify = xwayland_toplevel_set_title;
	wl_signal_add(&xsurface->events.set_title, &toplevel->set_title);
	toplevel->request_configure.notify = xwayland_toplevel_request_configure;
	wl_signal_add(&xsurface->events.request_configure,
		&toplevel->request_configure);
	toplevel->request_activate.notify = xwayland_toplevel_request_activate;
	wl_signal_add(&xsurface->events.request_activate,
		&toplevel->request_activate);
	toplevel->request_minimize.notify = xwayland_toplevel_request_minimize;
	wl_signal_add(&xsurface->events.request_minimize,
		&toplevel->request_minimize);
	toplevel->request_maximize.notify = xwayland_toplevel_request_maximize;
	wl_signal_add(&xsurface->events.request_maximize,
		&toplevel->request_maximize);
	toplevel->request_move.notify = xwayland_toplevel_request_move;
	wl_signal_add(&xsurface->events.request_move, &toplevel->request_move);
	toplevel->request_resize.notify = xwayland_toplevel_request_resize;
	wl_signal_add(&xsurface->events.request_resize,
		&toplevel->request_resize);
	if (xsurface->surface != NULL) {
		xwayland_toplevel_associate(&toplevel->associate, NULL);
	}
}

bool klest_xwayland_init(struct klest_server *server)
{
	server->xwayland = wlr_xwayland_create(server->display,
		server->compositor, false);
	if (server->xwayland == NULL) {
		wlr_log(WLR_INFO, "XWayland unavailable; continuing without X11 support");
		return false;
	}
	wlr_xwayland_set_seat(server->xwayland, server->seat);
	server->new_xwayland_surface.notify = server_new_xwayland_surface;
	wl_signal_add(&server->xwayland->events.new_surface,
		&server->new_xwayland_surface);
	return true;
}

static void xdg_popup_commit(struct wl_listener *listener, void *data)
{
	struct klest_popup *popup = wl_container_of(listener, popup, commit);
	(void)data;

	if (popup->xdg_popup->base->initial_commit) {
		wlr_xdg_surface_schedule_configure(popup->xdg_popup->base);
	}
}

static void xdg_popup_destroy(struct wl_listener *listener, void *data)
{
	struct klest_popup *popup = wl_container_of(listener, popup, destroy);
	(void)data;

	wl_list_remove(&popup->commit.link);
	wl_list_remove(&popup->destroy.link);
	free(popup);
}

static void server_new_xdg_popup(struct wl_listener *listener, void *data)
{
	struct wlr_xdg_popup *xdg_popup = data;
	(void)listener;

	/* The parent is either another xdg surface or a layer surface; both store
	 * their scene tree in the wlr object's `data` field. */
	struct wlr_scene_tree *parent_tree = NULL;
	struct wlr_xdg_surface *xdg_parent =
		wlr_xdg_surface_try_from_wlr_surface(xdg_popup->parent);
	if (xdg_parent != NULL) {
		parent_tree = xdg_parent->data;
	} else {
		struct wlr_layer_surface_v1 *layer_parent =
			wlr_layer_surface_v1_try_from_wlr_surface(xdg_popup->parent);
		if (layer_parent != NULL) {
			parent_tree = layer_parent->data;
		}
	}
	if (parent_tree == NULL) {
		return;
	}

	struct klest_popup *popup = calloc(1, sizeof(*popup));
	if (popup == NULL) {
		return;
	}
	popup->xdg_popup = xdg_popup;
	xdg_popup->base->data =
		wlr_scene_xdg_surface_create(parent_tree, xdg_popup->base);

	popup->commit.notify = xdg_popup_commit;
	wl_signal_add(&xdg_popup->base->surface->events.commit, &popup->commit);
	popup->destroy.notify = xdg_popup_destroy;
	wl_signal_add(&xdg_popup->events.destroy, &popup->destroy);
}

void klest_views_init(struct klest_server *server)
{
	wl_list_init(&server->toplevels);

	server->xdg_shell = wlr_xdg_shell_create(server->display, 3);

	server->new_xdg_toplevel.notify = server_new_xdg_toplevel;
	wl_signal_add(&server->xdg_shell->events.new_toplevel,
		&server->new_xdg_toplevel);
	server->new_xdg_popup.notify = server_new_xdg_popup;
	wl_signal_add(&server->xdg_shell->events.new_popup, &server->new_xdg_popup);
}
