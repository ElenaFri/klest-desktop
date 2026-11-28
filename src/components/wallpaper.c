/*
 * Klest — wallpaper decoding and scaling (ADR 0009 component support).
 *
 * Decoding is delegated to the vendored stb_image (PNG only). The scaler is a
 * small, dependency-free routine that covers the output and centre-crops, so it
 * can be unit-tested without a real image or a Wayland display.
 */

#define _POSIX_C_SOURCE 200809L

#include "components/wallpaper.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "stb_image.h"

/* Clamps a float colour channel (0..1) to a byte. */
static uint32_t channel_byte(float value)
{
	if (value < 0.0f) {
		value = 0.0f;
	} else if (value > 1.0f) {
		value = 1.0f;
	}
	return (uint32_t)(value * 255.0f + 0.5f);
}

/* Blends src over dst by alpha a (all 0..255), returning the opaque byte. */
static uint32_t blend_channel(uint32_t src, uint32_t dst, uint32_t a)
{
	return (src * a + dst * (255U - a) + 127U) / 255U;
}

bool klest_wallpaper_load(struct klest_wallpaper *wp, const char *path,
	const float background[4])
{
	memset(wp, 0, sizeof(*wp));
	if (path == NULL || path[0] == '\0') {
		return false;
	}

	int width = 0;
	int height = 0;
	int channels = 0;
	/* Force 4 channels so every pixel is RGBA regardless of the source. */
	unsigned char *rgba = stbi_load(path, &width, &height, &channels, 4);
	if (rgba == NULL || width <= 0 || height <= 0) {
		stbi_image_free(rgba);
		return false;
	}

	size_t count = (size_t)width * (size_t)height;
	uint32_t *pixels = malloc(count * sizeof(*pixels));
	if (pixels == NULL) {
		stbi_image_free(rgba);
		return false;
	}

	uint32_t bg_r = channel_byte(background[0]);
	uint32_t bg_g = channel_byte(background[1]);
	uint32_t bg_b = channel_byte(background[2]);
	for (size_t i = 0; i < count; i++) {
		const unsigned char *px = rgba + i * 4;
		uint32_t a = px[3];
		uint32_t r = blend_channel(px[0], bg_r, a);
		uint32_t g = blend_channel(px[1], bg_g, a);
		uint32_t b = blend_channel(px[2], bg_b, a);
		pixels[i] = 0xFF000000U | (r << 16) | (g << 8) | b;
	}
	stbi_image_free(rgba);

	wp->pixels = pixels;
	wp->width = (uint32_t)width;
	wp->height = (uint32_t)height;
	return true;
}

/* Reads one source pixel, clamping the coordinates to the image bounds. */
static uint32_t sample(const struct klest_wallpaper *wp, int64_t x, int64_t y)
{
	if (x < 0) {
		x = 0;
	} else if (x >= (int64_t)wp->width) {
		x = (int64_t)wp->width - 1;
	}
	if (y < 0) {
		y = 0;
	} else if (y >= (int64_t)wp->height) {
		y = (int64_t)wp->height - 1;
	}
	return wp->pixels[(size_t)y * wp->width + (size_t)x];
}

/* Bilinearly interpolates one channel (shift = 0/8/16) at (sx, sy). */
static uint32_t lerp_channel(const struct klest_wallpaper *wp, double sx,
	double sy, unsigned shift)
{
	int64_t x0 = (int64_t)floor(sx);
	int64_t y0 = (int64_t)floor(sy);
	double fx = sx - (double)x0;
	double fy = sy - (double)y0;

	double c00 = (double)((sample(wp, x0, y0) >> shift) & 0xFFU);
	double c10 = (double)((sample(wp, x0 + 1, y0) >> shift) & 0xFFU);
	double c01 = (double)((sample(wp, x0, y0 + 1) >> shift) & 0xFFU);
	double c11 = (double)((sample(wp, x0 + 1, y0 + 1) >> shift) & 0xFFU);

	double top = c00 + (c10 - c00) * fx;
	double bottom = c01 + (c11 - c01) * fx;
	double value = top + (bottom - top) * fy;
	return (uint32_t)(value + 0.5);
}

uint32_t *klest_wallpaper_scale_cover(const struct klest_wallpaper *wp,
	uint32_t width, uint32_t height)
{
	if (wp->pixels == NULL || wp->width == 0 || wp->height == 0 ||
			width == 0 || height == 0) {
		return NULL;
	}

	uint32_t *out = malloc((size_t)width * (size_t)height * sizeof(*out));
	if (out == NULL) {
		return NULL;
	}

	/* Cover: scale so the image fills the target on both axes, then centre the
	 * overflow. The displayed image is (width_scale >= 1 on at least one axis). */
	double ratio_x = (double)width / (double)wp->width;
	double ratio_y = (double)height / (double)wp->height;
	double ratio = ratio_x > ratio_y ? ratio_x : ratio_y;
	double inv = 1.0 / ratio;
	double base_x = ((double)wp->width * ratio - (double)width) / 2.0;
	double base_y = ((double)wp->height * ratio - (double)height) / 2.0;

	for (uint32_t y = 0; y < height; y++) {
		double sy = (base_y + (double)y + 0.5) * inv - 0.5;
		for (uint32_t x = 0; x < width; x++) {
			double sx = (base_x + (double)x + 0.5) * inv - 0.5;
			uint32_t r = lerp_channel(wp, sx, sy, 16);
			uint32_t g = lerp_channel(wp, sx, sy, 8);
			uint32_t b = lerp_channel(wp, sx, sy, 0);
			out[(size_t)y * width + x] =
				0xFF000000U | (r << 16) | (g << 8) | b;
		}
	}
	return out;
}

void klest_wallpaper_free(struct klest_wallpaper *wp)
{
	free(wp->pixels);
	wp->pixels = NULL;
	wp->width = 0;
	wp->height = 0;
}
