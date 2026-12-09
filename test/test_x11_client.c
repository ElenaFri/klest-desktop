/* Minimal XCB client used by the headless XWayland integration test. */
#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <sys/types.h>
#include <unistd.h>

#include <xcb/xcb.h>

static xcb_atom_t intern_atom(xcb_connection_t *connection, const char *name)
{
	xcb_intern_atom_cookie_t cookie = xcb_intern_atom(connection, 0,
		(uint16_t)strlen(name), name);
	xcb_intern_atom_reply_t *reply = xcb_intern_atom_reply(connection,
		cookie, NULL);
	if (reply == NULL) {
		return XCB_ATOM_NONE;
	}
	xcb_atom_t atom = reply->atom;
	free(reply);
	return atom;
}

static bool wait_for_configure_notify(xcb_connection_t *connection,
	xcb_window_t window, int16_t x, int16_t y, uint16_t width, uint16_t height)
{
	int fd = xcb_get_file_descriptor(connection);
	struct pollfd descriptor = {.fd = fd, .events = POLLIN};
	for (int waited = 0; waited < 5000; waited += 100) {
		int result = poll(&descriptor, 1, 100);
		if (result < 0) {
			if (errno == EINTR) {
				continue;
			}
			perror("poll X11 configure event");
			return false;
		}
		if (result == 0) {
			continue;
		}
		xcb_generic_event_t *event;
	while ((event = xcb_poll_for_event(connection)) != NULL) {
		bool configured = false;
		if ((event->response_type & 0x7f) == XCB_CONFIGURE_NOTIFY) {
			const xcb_configure_notify_event_t *notify =
				(xcb_configure_notify_event_t *)event;
			configured = notify->window == window &&
				notify->x == x && notify->y == y &&
				notify->width == width && notify->height == height;
		}
			free(event);
			if (configured) {
				return true;
			}
		}
		if (xcb_connection_has_error(connection) != 0) {
			return false;
		}
	}
	fprintf(stderr, "X11 test client: compositor did not configure the requested size\n");
	return false;
}

/* A compliant window manager announces itself through the EWMH
 * _NET_SUPPORTING_WM_CHECK property on the root window. Klest starts the
 * session as soon as the X server is reachable, but the XWM finishes its
 * root setup slightly later: mapping a window in that gap makes it miss the
 * MapNotify forever, so real clients and this test wait for the property. */
static bool wait_for_window_manager(xcb_connection_t *connection,
	xcb_window_t root)
{
	const xcb_atom_t wm_check = intern_atom(connection,
		"_NET_SUPPORTING_WM_CHECK");
	if (wm_check == XCB_ATOM_NONE) {
		fprintf(stderr, "X11 test client: cannot create WM check atom\n");
		return false;
	}
	for (int waited = 0; waited < 10000; waited += 50) {
		xcb_get_property_cookie_t cookie = xcb_get_property(connection, 0,
			root, wm_check, XCB_ATOM_WINDOW, 0, 1);
		xcb_get_property_reply_t *reply =
			xcb_get_property_reply(connection, cookie, NULL);
		bool present = reply != NULL &&
			xcb_get_property_value_length(reply) > 0;
		free(reply);
		if (present) {
			return true;
		}
		if (poll(NULL, 0, 50) < 0 && errno != EINTR) {
			perror("wait for X11 window manager");
			return false;
		}
	}
	fprintf(stderr, "X11 test client: window manager never appeared\n");
	return false;
}

static bool check_request(xcb_connection_t *connection,
	xcb_void_cookie_t cookie, const char *operation)
{
	xcb_generic_error_t *error = xcb_request_check(connection, cookie);
	if (error == NULL) {
		return true;
	}
	fprintf(stderr, "X11 test client: %s failed (X error %u)\n",
		operation, error->error_code);
	free(error);
	return false;
}

/* Sends an EWMH-style client message to the root window (WM_CHANGE_STATE,
 * _NET_WM_STATE, _NET_WM_MOVERESIZE...): how X11 clients ask the WM. */
static bool send_root_client_message(xcb_connection_t *connection,
	xcb_window_t root, xcb_atom_t type, xcb_window_t window,
	const uint32_t data[5])
{
	xcb_client_message_event_t message = {
		.response_type = XCB_CLIENT_MESSAGE,
		.format = 32,
		.type = type,
		.window = window,
	};
	memcpy(message.data.data32, data, sizeof(message.data.data32));
	return check_request(connection,
		xcb_send_event_checked(connection, 0, root,
			XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT,
			(const char *)&message), "send client message");
}

static bool wait_for_wayland_client_marker(const char *name)
{
	const char *dir = getenv("KLEST_TEST_XWAYLAND_DIR");
	if (dir == NULL || dir[0] == '\0') {
		fprintf(stderr, "X11 test client: marker directory is missing\n");
		return false;
	}
	char path[4096];
	int length = snprintf(path, sizeof(path), "%s/%s", dir, name);
	if (length < 0 || (size_t)length >= sizeof(path)) {
		fprintf(stderr, "X11 test client: marker path is too long\n");
		return false;
	}
	for (int waited = 0; waited < 10000; waited += 50) {
		if (access(path, F_OK) == 0) {
			return true;
		}
		if (poll(NULL, 0, 50) < 0 && errno != EINTR) {
			perror("wait for Wayland integration client");
			return false;
		}
	}
	fprintf(stderr, "X11 test client: '%s' marker never appeared\n", name);
	return false;
}

static bool create_done_marker(const char *name)
{
	const char *dir = getenv("KLEST_TEST_XWAYLAND_DIR");
	if (dir == NULL || dir[0] == '\0') {
		return false;
	}
	char path[4096];
	int length = snprintf(path, sizeof(path), "%s/%s", dir, name);
	if (length < 0 || (size_t)length >= sizeof(path)) {
		return false;
	}
	int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
	if (fd < 0) {
		return false;
	}
	return close(fd) == 0;
}

/* Override-redirect surfaces (menus, tooltips) are not toplevels: map one
 * and let the Wayland-side test assert it never shows up as a workspace
 * window. */
static bool exercise_override_redirect(xcb_connection_t *connection,
	xcb_screen_t *screen)
{
	if (!wait_for_wayland_client_marker("x11-or")) {
		return false;
	}
	xcb_window_t override_window = xcb_generate_id(connection);
	uint32_t override_attributes[] = {1};
	if (!check_request(connection,
			xcb_create_window_checked(connection, XCB_COPY_FROM_PARENT,
				override_window, screen->root, 8, 8, 120, 60, 0,
				XCB_WINDOW_CLASS_INPUT_OUTPUT, screen->root_visual,
				XCB_CW_OVERRIDE_REDIRECT, override_attributes),
			"create override-redirect window") ||
			!check_request(connection,
				xcb_map_window_checked(connection, override_window),
				"map override-redirect window")) {
		return false;
	}
	(void)xcb_flush(connection);
	/* Draw and move the window so its compositor-side surface actually maps
	 * and repositions (override-redirect windows manage themselves). */
	xcb_gcontext_t context = xcb_generate_id(connection);
	uint32_t foreground = screen->white_pixel;
	xcb_rectangle_t content = {.x = 0, .y = 0, .width = 120, .height = 60};
	uint32_t new_position[] = {16, 20};
	if (!check_request(connection,
			xcb_create_gc_checked(connection, context, override_window,
				XCB_GC_FOREGROUND, &foreground),
			"create override-redirect context") ||
			!check_request(connection,
				xcb_poly_fill_rectangle_checked(connection, override_window,
					context, 1, &content),
				"draw override-redirect content") ||
			!check_request(connection,
				xcb_configure_window_checked(connection, override_window,
					XCB_CONFIG_WINDOW_X | XCB_CONFIG_WINDOW_Y,
					new_position), "move override-redirect window")) {
		return false;
	}
	(void)xcb_flush(connection);
	/* Give the compositor time to see the override-redirect surface. */
	if (poll(NULL, 0, 300) < 0 && errno != EINTR) {
		perror("wait for override-redirect visibility");
	}
	if (!check_request(connection,
			xcb_destroy_window_checked(connection, override_window),
			"destroy override-redirect window") ||
			!check_request(connection,
				xcb_free_gc_checked(connection, context),
			"release override-redirect context") ||
			!create_done_marker("x11-or-done")) {
		return false;
	}
	return true;
}

/* Confirms on the X side that a compositor-driven state change reached the
 * EWMH hints: Klest must keep _NET_WM_STATE in sync when the workspace
 * protocol maximizes the window. */
static bool wait_for_net_wm_state(xcb_connection_t *connection,
	xcb_window_t target, xcb_atom_t property, xcb_atom_t wanted)
{
	for (int waited = 0; waited < 10000; waited += 50) {
		xcb_get_property_cookie_t cookie = xcb_get_property(connection, 0,
			target, property, XCB_ATOM_ANY, 0, 32);
		xcb_get_property_reply_t *reply =
			xcb_get_property_reply(connection, cookie, NULL);
		bool found = false;
		if (reply != NULL) {
			xcb_atom_t *atoms = xcb_get_property_value(reply);
			int count = xcb_get_property_value_length(reply) /
				(int)sizeof(xcb_atom_t);
			for (int i = 0; i < count; i++) {
				if (atoms[i] == wanted) {
					found = true;
					break;
				}
			}
			free(reply);
		} else {
			fprintf(stderr, "X11 test client: _NET_WM_STATE read failed\n");
			return false;
		}
		if (found) {
			return true;
		}
		if (poll(NULL, 0, 50) < 0 && errno != EINTR) {
			perror("wait for _NET_WM_STATE");
			return false;
		}
	}
	fprintf(stderr, "X11 test client: _NET_WM_STATE never gained the hint\n");
	return false;
}

int main(void)
{
	if (!wait_for_wayland_client_marker("x11-ready")) {
		return 1;
	}
	int screen_number = 0;
	xcb_connection_t *connection = xcb_connect(NULL, &screen_number);
	if (connection == NULL || xcb_connection_has_error(connection) != 0) {
		fprintf(stderr, "X11 test client: cannot connect to DISPLAY\n");
		if (connection != NULL) {
			xcb_disconnect(connection);
		}
		return 1;
	}

	xcb_screen_iterator_t screen_iterator =
		xcb_setup_roots_iterator(xcb_get_setup(connection));
	for (int index = 0; index < screen_number; index++) {
		xcb_screen_next(&screen_iterator);
	}
	if (screen_iterator.data == NULL) {
		fprintf(stderr, "X11 test client: X screen is unavailable\n");
		xcb_disconnect(connection);
		return 1;
	}
	if (!wait_for_window_manager(connection, screen_iterator.data->root)) {
		xcb_disconnect(connection);
		return 1;
	}

	const char title[] = "Klest X11 integration test";
	const char configured_title[] = "Klest X11 configured integration test";
	const char dialog_title[] = "Klest X11 transient dialog";
	const xcb_atom_t wm_name = intern_atom(connection, "WM_NAME");
	const xcb_atom_t net_wm_name = intern_atom(connection, "_NET_WM_NAME");
	const xcb_atom_t utf8_string = intern_atom(connection, "UTF8_STRING");
	const xcb_atom_t net_active_window =
		intern_atom(connection, "_NET_ACTIVE_WINDOW");
	const xcb_atom_t wm_change_state = intern_atom(connection, "WM_CHANGE_STATE");
	const xcb_atom_t net_wm_state = intern_atom(connection, "_NET_WM_STATE");
	const xcb_atom_t net_wm_state_maximized =
		intern_atom(connection, "_NET_WM_STATE_MAXIMIZED_VERT");
	const xcb_atom_t net_wm_state_maximized_horz =
		intern_atom(connection, "_NET_WM_STATE_MAXIMIZED_HORZ");
	const xcb_atom_t net_wm_move_resize =
		intern_atom(connection, "_NET_WM_MOVERESIZE");
	if (wm_name == XCB_ATOM_NONE || net_wm_name == XCB_ATOM_NONE ||
			utf8_string == XCB_ATOM_NONE ||
			net_active_window == XCB_ATOM_NONE ||
			wm_change_state == XCB_ATOM_NONE ||
			net_wm_state == XCB_ATOM_NONE ||
			net_wm_state_maximized == XCB_ATOM_NONE ||
			net_wm_state_maximized_horz == XCB_ATOM_NONE ||
			net_wm_move_resize == XCB_ATOM_NONE) {
		fprintf(stderr, "X11 test client: cannot create title atoms\n");
		xcb_disconnect(connection);
		return 1;
	}

	xcb_window_t window = xcb_generate_id(connection);
	uint32_t event_mask = XCB_EVENT_MASK_STRUCTURE_NOTIFY |
		XCB_EVENT_MASK_EXPOSURE;
	uint32_t window_attributes[] = {
		screen_iterator.data->white_pixel,
		event_mask,
	};
	bool created = check_request(connection,
		xcb_create_window_checked(connection, XCB_COPY_FROM_PARENT, window,
			screen_iterator.data->root, 32, 32, 240, 120, 0,
			XCB_WINDOW_CLASS_INPUT_OUTPUT, screen_iterator.data->root_visual,
			XCB_CW_BACK_PIXEL | XCB_CW_EVENT_MASK, window_attributes),
		"create window");
	xcb_gcontext_t context = xcb_generate_id(connection);
	uint32_t foreground = screen_iterator.data->white_pixel;
	xcb_rectangle_t content = {.x = 0, .y = 0, .width = 240, .height = 120};
	if (!created ||
			!check_request(connection,
				xcb_change_property_checked(connection, XCB_PROP_MODE_REPLACE,
					window, wm_name, XCB_ATOM_STRING, 8,
					(uint32_t)(sizeof(title) - 1), title), "set WM_NAME") ||
			!check_request(connection,
				xcb_change_property_checked(connection, XCB_PROP_MODE_REPLACE,
					window, net_wm_name, utf8_string, 8,
					(uint32_t)(sizeof(title) - 1), title), "set _NET_WM_NAME") ||
			!check_request(connection, xcb_map_window_checked(connection, window),
				"map window") ||
			!check_request(connection,
				xcb_create_gc_checked(connection, context, window,
					XCB_GC_FOREGROUND, &foreground), "create window drawing context") ||
			!check_request(connection,
				xcb_poly_fill_rectangle_checked(connection, window, context, 1,
					&content), "draw window content") ||
			!check_request(connection, xcb_free_gc_checked(connection, context),
				"release window drawing context")) {
		xcb_disconnect(connection);
		return 1;
	}

	/* The geometry/title phase runs only once the Wayland-side test has
	 * seen the initial mapping: staging it right after the first X11 map
	 * races the compositor's event loop (the configure request would be
	 * answered too late), so each step gets an explicit rendezvous. */
	if (!wait_for_wayland_client_marker("x11-configure")) {
		xcb_disconnect(connection);
		return 1;
	}

	const uint32_t requested_geometry[] = {48, 52, 320, 180};
	if (!check_request(connection,
			xcb_configure_window_checked(connection, window,
				XCB_CONFIG_WINDOW_X | XCB_CONFIG_WINDOW_Y |
				XCB_CONFIG_WINDOW_WIDTH | XCB_CONFIG_WINDOW_HEIGHT,
				requested_geometry), "request window geometry") ||
			!wait_for_configure_notify(connection, window, 48, 52, 320, 180) ||
			!check_request(connection,
				xcb_change_property_checked(connection, XCB_PROP_MODE_REPLACE,
					window, wm_name, XCB_ATOM_STRING, 8,
					(uint32_t)(sizeof(configured_title) - 1), configured_title),
				"update WM_NAME") ||
			!check_request(connection,
				xcb_change_property_checked(connection, XCB_PROP_MODE_REPLACE,
					window, net_wm_name, utf8_string, 8,
					(uint32_t)(sizeof(configured_title) - 1), configured_title),
				"update _NET_WM_NAME")) {
		xcb_disconnect(connection);
		return 1;
	}

	/* The Wayland side maximized us through its workspace protocol: verify
	 * the EWMH hint made it to the X server, then let it unmaximize. */
	if (!wait_for_wayland_client_marker("x11-wm-check") ||
			!wait_for_net_wm_state(connection, window, net_wm_state,
				net_wm_state_maximized) ||
			!create_done_marker("x11-wm-checked")) {
		xcb_disconnect(connection);
		return 1;
	}

	/* Maximize ourselves the EWMH way (_NET_WM_STATE Add, then Remove): both
	 * client messages must reach the compositor as maximize requests. */
	if (!wait_for_wayland_client_marker("x11-selfmax")) {
		xcb_disconnect(connection);
		return 1;
	}
	xcb_client_message_event_t net_wm_state_add = {
		.response_type = XCB_CLIENT_MESSAGE,
		.format = 32,
		.type = net_wm_state,
		.window = window,
	};
	net_wm_state_add.data.data32[0] = 1; /* _NET_WM_STATE_ADD */
	net_wm_state_add.data.data32[1] = net_wm_state_maximized;
	net_wm_state_add.data.data32[2] = net_wm_state_maximized_horz;
	if (!check_request(connection,
			xcb_send_event_checked(connection, 0, screen_iterator.data->root,
				XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT,
				(const char *)&net_wm_state_add),
			"request self maximize") ||
			!wait_for_wayland_client_marker("x11-selfmax-off")) {
		xcb_disconnect(connection);
		return 1;
	}
	xcb_client_message_event_t net_wm_state_remove = net_wm_state_add;
	net_wm_state_remove.data.data32[0] = 0; /* _NET_WM_STATE_REMOVE */
	if (!check_request(connection,
			xcb_send_event_checked(connection, 0, screen_iterator.data->root,
				XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT,
				(const char *)&net_wm_state_remove),
			"request self unmaximize")) {
		xcb_disconnect(connection);
		return 1;
	}
	(void)xcb_flush(connection);

	/* Move and resize ourselves: the WM-mediated configure round trip must
	 * keep the compositor's view of our geometry in sync. */
	if (!wait_for_wayland_client_marker("x11-move")) {
		xcb_disconnect(connection);
		return 1;
	}
	const uint32_t moved_geometry[] = {60, 64, 300, 160};
	if (!check_request(connection,
			xcb_configure_window_checked(connection, window,
				XCB_CONFIG_WINDOW_X | XCB_CONFIG_WINDOW_Y |
				XCB_CONFIG_WINDOW_WIDTH | XCB_CONFIG_WINDOW_HEIGHT,
				moved_geometry), "move window") ||
			!wait_for_configure_notify(connection, window, 60, 64, 300, 160) ||
			!create_done_marker("x11-moved")) {
		xcb_disconnect(connection);
		return 1;
	}

	/* Interactive resize started by ourselves (_NET_WM_MOVERESIZE, bottom
	 * right corner): the WM grabs, follows the pointer and grants the new
	 * geometry. */
	if (!wait_for_wayland_client_marker("x11-resize")) {
		xcb_disconnect(connection);
		return 1;
	}
	/* EWMH layout: data32[2] is the direction (the WM reads only that). */
	uint32_t resize_request[5] = {210, 144, 4, 1, 1};
	/* _NET_WM_MOVERESIZE_SIZE_BOTTOMRIGHT */
	if (!send_root_client_message(connection, screen_iterator.data->root,
			net_wm_move_resize, window, resize_request) ||
			!create_done_marker("x11-resizing") ||
			!wait_for_configure_notify(connection, window, 60, 64, 350, 186) ||
			!create_done_marker("x11-resized")) {
		xcb_disconnect(connection);
		return 1;
	}

	/* Interactive move, same handshake: the client message starts the grab
	 * and the drag lands on the granted position. */
	if (!wait_for_wayland_client_marker("x11-move-grab")) {
		xcb_disconnect(connection);
		return 1;
	}
	uint32_t move_request[5] = {100, 100, 8, 1, 1}; /* _NET_WM_MOVERESIZE_MOVE */
	if (!send_root_client_message(connection, screen_iterator.data->root,
			net_wm_move_resize, window, move_request) ||
			!create_done_marker("x11-moving") ||
			!wait_for_configure_notify(connection, window, 110, 94, 350, 186) ||
			!create_done_marker("x11-move-grabbed")) {
		xcb_disconnect(connection);
		return 1;
	}

	/* Minimize ourselves the ICCCM way (WM_CHANGE_STATE/IconicState): the
	 * compositor must honor it and report the window minimized. */
	if (!wait_for_wayland_client_marker("x11-self")) {
		xcb_disconnect(connection);
		return 1;
	}
	xcb_client_message_event_t change_state = {
		.response_type = XCB_CLIENT_MESSAGE,
		.format = 32,
		.type = wm_change_state,
		.window = window,
	};
	change_state.data.data32[0] = 3; /* IconicState */
	if (!check_request(connection,
			xcb_send_event_checked(connection, 0, screen_iterator.data->root,
				XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT,
				(const char *)&change_state), "request self minimize")) {
		xcb_disconnect(connection);
		return 1;
	}
	(void)xcb_flush(connection);

	/* Open a transient dialog (WM_TRANSIENT_FOR): it is a regular
	 * application window and must be tracked as a toplevel. */
	if (!wait_for_wayland_client_marker("x11-dialog")) {
		xcb_disconnect(connection);
		return 1;
	}
	xcb_window_t dialog = xcb_generate_id(connection);
	uint32_t dialog_attributes[] = {
		screen_iterator.data->black_pixel,
		XCB_EVENT_MASK_EXPOSURE,
	};
	if (!check_request(connection,
			xcb_create_window_checked(connection, XCB_COPY_FROM_PARENT, dialog,
				screen_iterator.data->root, 80, 80, 200, 100, 0,
				XCB_WINDOW_CLASS_INPUT_OUTPUT,
				screen_iterator.data->root_visual,
				XCB_CW_BACK_PIXEL | XCB_CW_EVENT_MASK,
				dialog_attributes), "create dialog") ||
			!check_request(connection,
				xcb_change_property_checked(connection, XCB_PROP_MODE_REPLACE,
					dialog, XCB_ATOM_WM_TRANSIENT_FOR, XCB_ATOM_WINDOW, 32,
					1, &window), "set WM_TRANSIENT_FOR") ||
			!check_request(connection,
				xcb_change_property_checked(connection, XCB_PROP_MODE_REPLACE,
					dialog, wm_name, XCB_ATOM_STRING, 8,
					(uint32_t)(sizeof(dialog_title) - 1), dialog_title),
				"set dialog WM_NAME") ||
			!check_request(connection,
				xcb_change_property_checked(connection, XCB_PROP_MODE_REPLACE,
					dialog, net_wm_name, utf8_string, 8,
					(uint32_t)(sizeof(dialog_title) - 1), dialog_title),
				"set dialog _NET_WM_NAME") ||
			!check_request(connection,
				xcb_map_window_checked(connection, dialog), "map dialog")) {
		xcb_disconnect(connection);
		return 1;
	}
	/* Draw content so the compositor-side surface actually maps. */
	xcb_gcontext_t dialog_context = xcb_generate_id(connection);
	uint32_t dialog_foreground = screen_iterator.data->white_pixel;
	xcb_rectangle_t dialog_content = {.x = 0, .y = 0, .width = 200, .height = 100};
	if (!check_request(connection,
			xcb_create_gc_checked(connection, dialog_context, dialog,
				XCB_GC_FOREGROUND, &dialog_foreground),
			"create dialog context") ||
			!check_request(connection,
				xcb_poly_fill_rectangle_checked(connection, dialog,
				dialog_context, 1, &dialog_content), "draw dialog content") ||
			!check_request(connection,
				xcb_free_gc_checked(connection, dialog_context),
				"release dialog context")) {
		xcb_disconnect(connection);
		return 1;
	}
	(void)xcb_flush(connection);

	/* Close the dialog on request: the compositor must report it closed. */
	if (!wait_for_wayland_client_marker("x11-dialog-close")) {
		xcb_disconnect(connection);
		return 1;
	}
	if (!check_request(connection,
			xcb_destroy_window_checked(connection, dialog), "close dialog")) {
		xcb_disconnect(connection);
		return 1;
	}
	(void)xcb_flush(connection);

	/* Override-redirect surfaces (menus, tooltips) are not toplevels: map
	 * one and let the Wayland-side test assert it never shows up as a
	 * workspace window. */
	if (!exercise_override_redirect(connection, screen_iterator.data)) {
		xcb_disconnect(connection);
		return 1;
	}

	/* Taskbar-style activation request: the compositor must give our window
	 * focus back. */
	if (!wait_for_wayland_client_marker("x11-activate")) {
		xcb_disconnect(connection);
		return 1;
	}
	xcb_client_message_event_t activation = {
		.response_type = XCB_CLIENT_MESSAGE,
		.format = 32,
		.type = net_active_window,
		.window = window,
	};
	activation.data.data32[0] = 1; /* source indication: application */
	if (!check_request(connection,
			xcb_send_event_checked(connection, 0, screen_iterator.data->root,
				XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT,
				(const char *)&activation), "request window activation")) {
		xcb_disconnect(connection);
		return 1;
	}
	(void)xcb_flush(connection);

	/* Close the window mid-session: the compositor must report it closed. */
	if (!wait_for_wayland_client_marker("x11-close")) {
		xcb_disconnect(connection);
		return 1;
	}
	if (!check_request(connection,
			xcb_destroy_window_checked(connection, window), "close window")) {
		xcb_disconnect(connection);
		return 1;
	}
	(void)xcb_flush(connection);
	xcb_disconnect(connection);
	return 0;
}
