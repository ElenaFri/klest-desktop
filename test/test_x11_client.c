/* Minimal XCB client used by the headless XWayland integration test. */
#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <poll.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
	xcb_window_t window, uint16_t width, uint16_t height)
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
				xcb_configure_notify_event_t *notify =
					(xcb_configure_notify_event_t *)event;
				configured = notify->window == window &&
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

static bool wait_for_wayland_client_ready(void)
{
	const char *path = getenv("KLEST_TEST_XWAYLAND_READY");
	if (path == NULL || path[0] == '\0') {
		fprintf(stderr, "X11 test client: readiness marker path is missing\n");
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
	fprintf(stderr, "X11 test client: Wayland test client did not become ready\n");
	return false;
}

int main(void)
{
	if (!wait_for_wayland_client_ready()) {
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

	const char title[] = "Klest X11 integration test";
	const char configured_title[] = "Klest X11 configured integration test";
	const xcb_atom_t wm_name = intern_atom(connection, "WM_NAME");
	const xcb_atom_t net_wm_name = intern_atom(connection, "_NET_WM_NAME");
	const xcb_atom_t utf8_string = intern_atom(connection, "UTF8_STRING");
	if (wm_name == XCB_ATOM_NONE || net_wm_name == XCB_ATOM_NONE ||
			utf8_string == XCB_ATOM_NONE) {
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

	const uint32_t requested_geometry[] = {48, 52, 320, 180};
	if (!check_request(connection,
			xcb_configure_window_checked(connection, window,
				XCB_CONFIG_WINDOW_X | XCB_CONFIG_WINDOW_Y |
				XCB_CONFIG_WINDOW_WIDTH | XCB_CONFIG_WINDOW_HEIGHT,
				requested_geometry), "request window geometry") ||
			!wait_for_configure_notify(connection, window, 320, 180) ||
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

	/* Keep the top-level mapped until the Wayland-side test has observed it.
	 * The compositor shutdown closes this connection and ends the test client. */
	int fd = xcb_get_file_descriptor(connection);
	struct pollfd descriptor = {.fd = fd, .events = POLLIN};
	for (int waited = 0; waited < 10000; waited += 100) {
		int result = poll(&descriptor, 1, 100);
		if (result < 0) {
			continue;
		}
		if (result == 0) {
			continue;
		}
		if (descriptor.revents & (POLLERR | POLLHUP | POLLNVAL)) {
			break;
		}
		xcb_generic_event_t *event;
		while ((event = xcb_poll_for_event(connection)) != NULL) {
			free(event);
		}
		if (xcb_connection_has_error(connection) != 0) {
			break;
		}
	}
	xcb_disconnect(connection);
	return 0;
}
