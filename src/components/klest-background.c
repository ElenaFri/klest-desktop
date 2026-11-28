/*
 * Klest — Wayland background client (ADR 0009).
 *
 * Fills its output with a wallpaper image when appearance.background_image is
 * set, falling back to the solid appearance.background_color otherwise. SIGHUP
 * reloads the configuration and redraws, so the wallpaper can change without
 * restarting the session.
 */
#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/signalfd.h>
#include <unistd.h>

#include <wayland-client.h>

#include "components/wallpaper.h"
#include "config/config.h"
#include "wayland/layer_client.h"
#include "wayland/shm.h"
#include "wlr-layer-shell-unstable-v1-client-protocol.h"

struct background {
	struct klest_layer_client layer;
	struct wl_buffer *buffer;
	float color[4];
	struct klest_wallpaper wallpaper; /* empty when no image is configured */
	bool has_image;
	uint32_t mapped_width;
	uint32_t mapped_height;
};

static uint8_t color_byte(float value)
{
	if (value < 0.0f) {
		value = 0.0f;
	} else if (value > 1.0f) {
		value = 1.0f;
	}
	return (uint8_t)(value * 255.0f + 0.5f);
}

static uint32_t premultiplied_argb(const float color[4])
{
	uint8_t alpha = color_byte(color[3]);
	uint8_t red = (uint8_t)((color_byte(color[0]) * alpha + 127U) / 255U);
	uint8_t green = (uint8_t)((color_byte(color[1]) * alpha + 127U) / 255U);
	uint8_t blue = (uint8_t)((color_byte(color[2]) * alpha + 127U) / 255U);
	return ((uint32_t)alpha << 24) | ((uint32_t)red << 16) |
		((uint32_t)green << 8) | (uint32_t)blue;
}

/* Reloads appearance settings and the wallpaper image into `background`. A
 * missing or undecodable image is not fatal: has_image stays false and the
 * solid colour is used. */
static void load_appearance(struct background *background)
{
	struct klest_config config;
	(void)klest_config_load(&config, NULL);
	memcpy(background->color, config.background_color,
		sizeof(background->color));

	klest_wallpaper_free(&background->wallpaper);
	background->has_image = klest_wallpaper_load(&background->wallpaper,
		config.background_image, config.background_color);
	if (config.background_image[0] != '\0' && !background->has_image) {
		fprintf(stderr, "klest-background: cannot load wallpaper '%s'\n",
			config.background_image);
	}
}

/* Builds a buffer for the current output size: the scaled wallpaper when one is
 * loaded, otherwise a solid colour. Falls back to the solid colour if scaling
 * or image buffer creation fails. */
static struct wl_buffer *build_buffer(struct background *background)
{
	struct klest_layer_client *layer = &background->layer;
	if (background->has_image) {
		uint32_t *scaled = klest_wallpaper_scale_cover(&background->wallpaper,
			layer->width, layer->height);
		if (scaled != NULL) {
			struct wl_buffer *buffer = klest_shm_buffer_create_from_data(
				layer->shm, layer->width, layer->height,
				(int32_t)layer->width * 4, scaled);
			free(scaled);
			if (buffer != NULL) {
				return buffer;
			}
		}
	}
	uint32_t pixel = premultiplied_argb(background->color);
	return klest_shm_buffer_create(layer->shm, layer->width, layer->height,
		pixel);
}

static bool update_background_buffer(struct background *background)
{
	struct klest_layer_client *layer = &background->layer;
	struct wl_buffer *buffer = build_buffer(background);
	if (buffer == NULL) {
		return false;
	}
	if (!klest_layer_client_present(layer, buffer, layer->width, layer->height)) {
		wl_buffer_destroy(buffer);
		return false;
	}
	struct wl_buffer *old_buffer = background->buffer;
	background->buffer = buffer;
	background->mapped_width = layer->width;
	background->mapped_height = layer->height;
	if (old_buffer != NULL) {
		wl_buffer_destroy(old_buffer);
	}
	return true;
}

/* Sets up a signalfd that delivers SIGHUP, blocking normal delivery so the fd
 * is the only consumer. Returns -1 on failure (reload is then unavailable). */
static int reload_signal_fd(void)
{
	sigset_t mask;
	sigemptyset(&mask);
	sigaddset(&mask, SIGHUP);
	if (sigprocmask(SIG_BLOCK, &mask, NULL) != 0) {
		return -1;
	}
	return signalfd(-1, &mask, SFD_NONBLOCK | SFD_CLOEXEC);
}

/* Drains the signalfd and returns true if at least one SIGHUP was pending. */
static bool drain_reload(int fd)
{
	bool reload = false;
	struct signalfd_siginfo info;
	for (;;) {
		ssize_t bytes = read(fd, &info, sizeof(info));
		if (bytes != (ssize_t)sizeof(info)) {
			break;
		}
		reload = true;
	}
	return reload;
}

static bool handle_reload(struct background *background, const struct pollfd *fd)
{
	if ((fd->revents & POLLIN) == 0 || !drain_reload(fd->fd)) {
		return true;
	}
	load_appearance(background);
	return update_background_buffer(background);
}

static bool dispatch_wayland(struct wl_display *display,
	const struct pollfd *fd)
{
	if (fd->revents & POLLIN) {
		return wl_display_dispatch(display) >= 0;
	}
	wl_display_dispatch_pending(display);
	return true;
}

static bool resize_if_needed(struct background *background)
{
	const struct klest_layer_client *layer = &background->layer;
	if (layer->width == background->mapped_width &&
			layer->height == background->mapped_height) {
		return true;
	}
	return update_background_buffer(background);
}

static bool run_background(struct background *background, bool once)
{
	if (!update_background_buffer(background)) {
		return false;
	}
	if (once) {
		return klest_layer_client_unmap(&background->layer);
	}

	struct wl_display *display = background->layer.display;
	int reload_fd = reload_signal_fd();
	struct pollfd fds[2] = {
		{ .fd = wl_display_get_fd(display), .events = POLLIN },
		{ .fd = reload_fd, .events = POLLIN },
	};
	nfds_t nfds = reload_fd >= 0 ? 2 : 1;

	while (!background->layer.closed) {
		wl_display_flush(display);
		int result = poll(fds, nfds, -1);
		if (result < 0) {
			if (errno == EINTR) {
				continue;
			}
			if (reload_fd >= 0) {
				close(reload_fd);
			}
			return false;
		}
		if (nfds == 2 && !handle_reload(background, &fds[1])) {
			if (reload_fd >= 0) {
				close(reload_fd);
			}
			return false;
		}
		if (!dispatch_wayland(display, &fds[0]) ||
				!resize_if_needed(background)) {
			if (reload_fd >= 0) {
				close(reload_fd);
			}
			return false;
		}
	}

	if (reload_fd >= 0) {
		close(reload_fd);
	}
	return true;
}

static void finish_background(struct background *background)
{
	if (background->buffer != NULL) {
		wl_buffer_destroy(background->buffer);
	}
	klest_wallpaper_free(&background->wallpaper);
	klest_layer_client_finish(&background->layer);
}

static int usage(const char *program)
{
	fprintf(stderr, "Usage: %s [--once]\n", program);
	return 2;
}

int main(int argc, char *argv[])
{
	bool once = false;
	if (argc == 2 && strcmp(argv[1], "--once") == 0) {
		once = true;
	} else if (argc != 1) {
		return usage(argv[0]);
	}

	struct background background = {0};
	load_appearance(&background);

	struct klest_layer_client *layer = &background.layer;
	const struct klest_layer_surface_spec spec = {
		.layer = ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND,
		.namespace = "klest-background",
		.anchors = ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP |
			ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
			ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT |
			ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT,
		.exclusive_zone = -1,
	};
	bool ok = klest_layer_client_connect(layer) &&
		klest_layer_client_create_surface(layer, &spec) &&
		klest_layer_client_wait_configure(layer);
	klest_layer_client_set_opaque(layer, true);
	if (ok) {
		ok = run_background(&background, once);
	}

	finish_background(&background);
	return ok ? 0 : 1;
}
