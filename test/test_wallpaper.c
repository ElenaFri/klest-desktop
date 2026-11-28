/*
 * Klest — wallpaper decoding and scaling unit tests.
 *
 * Exercises the substance of the scaler (identity, cover-cropping, up/down
 * scaling, invalid input) and the real decode + alpha-flattening path through a
 * tiny embedded PNG. Trivial getters are not tested.
 */

#define _POSIX_C_SOURCE 200809L

#include "components/wallpaper.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Allocates a wallpaper from a copy of `src` so klest_wallpaper_free() owns it. */
static struct klest_wallpaper make_wallpaper(uint32_t w, uint32_t h,
	const uint32_t *src)
{
	struct klest_wallpaper wp = { .width = w, .height = h };
	wp.pixels = malloc((size_t)w * h * sizeof(*wp.pixels));
	assert(wp.pixels != NULL);
	memcpy(wp.pixels, src, (size_t)w * h * sizeof(*wp.pixels));
	return wp;
}

/* Scaling to the source size reproduces every pixel exactly (sample centres
 * land on source pixel centres, so no interpolation blurs the content). */
static void test_scale_identity(void)
{
	const uint32_t src[4] = {
		0xFF102030U, 0xFF405060U,
		0xFF708090U, 0xFFA0B0C0U,
	};
	struct klest_wallpaper wp = make_wallpaper(2, 2, src);

	uint32_t *out = klest_wallpaper_scale_cover(&wp, 2, 2);
	assert(out != NULL);
	for (int i = 0; i < 4; i++) {
		assert(out[i] == src[i]);
	}

	free(out);
	klest_wallpaper_free(&wp);
}

/* A wide image scaled to a square covers and centre-crops: the single output
 * pixel samples the middle, i.e. the average of the two source columns. */
static void test_scale_cover_crops_center(void)
{
	const uint32_t src[2] = { 0xFF112233U, 0xFF445566U };
	struct klest_wallpaper wp = make_wallpaper(2, 1, src);

	uint32_t *out = klest_wallpaper_scale_cover(&wp, 1, 1);
	assert(out != NULL);
	/* Midpoint of 0x11/0x44, 0x22/0x55, 0x33/0x66, alpha forced opaque. */
	assert(out[0] == 0xFF2B3C4DU);

	free(out);
	klest_wallpaper_free(&wp);
}

/* Upscaling preserves the corner colours and never produces a transparent
 * pixel (the surface behind the wallpaper must stay fully covered). */
static void test_scale_up_preserves_corners(void)
{
	const uint32_t src[4] = {
		0xFF000000U, 0xFFFFFFFFU,
		0xFF808080U, 0xFF202020U,
	};
	struct klest_wallpaper wp = make_wallpaper(2, 2, src);

	uint32_t width = 4;
	uint32_t height = 4;
	uint32_t *out = klest_wallpaper_scale_cover(&wp, width, height);
	assert(out != NULL);

	assert(out[0] == src[0]);                               /* top-left */
	assert(out[width - 1] == src[1]);                       /* top-right */
	assert(out[(height - 1) * width] == src[2]);            /* bottom-left */
	assert(out[height * width - 1] == src[3]);              /* bottom-right */
	for (uint32_t i = 0; i < width * height; i++) {
		assert((out[i] >> 24) == 0xFFU);
	}

	free(out);
	klest_wallpaper_free(&wp);
}

/* Downscaling just has to succeed and stay opaque; exact values are not the
 * contract, so we only check it produces a well-formed buffer. */
static void test_scale_down_succeeds(void)
{
	uint32_t src[16];
	for (int i = 0; i < 16; i++) {
		src[i] = 0xFF000000U | (uint32_t)(i * 0x101010);
	}
	struct klest_wallpaper wp = make_wallpaper(4, 4, src);

	uint32_t *out = klest_wallpaper_scale_cover(&wp, 2, 2);
	assert(out != NULL);
	for (int i = 0; i < 4; i++) {
		assert((out[i] >> 24) == 0xFFU);
	}

	free(out);
	klest_wallpaper_free(&wp);
}

/* Invalid inputs return NULL instead of allocating or dereferencing junk. */
static void test_scale_invalid_input(void)
{
	const uint32_t src[1] = { 0xFF123456U };
	struct klest_wallpaper wp = make_wallpaper(1, 1, src);

	assert(klest_wallpaper_scale_cover(&wp, 0, 4) == NULL);
	assert(klest_wallpaper_scale_cover(&wp, 4, 0) == NULL);

	struct klest_wallpaper empty = {0};
	assert(klest_wallpaper_scale_cover(&empty, 4, 4) == NULL);

	klest_wallpaper_free(&wp);
}

/* ------------------------------------------------------------------ */

/* A 2x2 PNG: (0,0) red, (1,0) green, (0,1) blue, all opaque; (1,1) white at
 * alpha 128. Decoded, (1,1) must flatten against the background colour. */
static const unsigned char PNG_2X2[] = {
	0x89,0x50,0x4e,0x47,0x0d,0x0a,0x1a,0x0a,0x00,0x00,0x00,0x0d,0x49,0x48,0x44,
	0x52,0x00,0x00,0x00,0x02,0x00,0x00,0x00,0x02,0x08,0x06,0x00,0x00,0x00,0x72,
	0xb6,0x0d,0x24,0x00,0x00,0x00,0x13,0x49,0x44,0x41,0x54,0x78,0xda,0x63,0xf8,
	0xcf,0xc0,0xf0,0x1f,0x0c,0x81,0x34,0x08,0x34,0x00,0x00,0x49,0x49,0x09,0x78,
	0x9c,0x51,0x17,0x92,0x00,0x00,0x00,0x00,0x49,0x45,0x4e,0x44,0xae,0x42,0x60,
	0x82,
};

static void write_file(const char *path, const void *data, size_t len)
{
	FILE *f = fopen(path, "wb");
	assert(f != NULL);
	assert(fwrite(data, 1, len, f) == len);
	assert(fclose(f) == 0);
}

/* Decoding keeps opaque pixels verbatim and flattens translucent ones over the
 * configured background colour, so the result is a fully opaque image. */
static void test_load_decodes_and_flattens_alpha(void)
{
	const char *path = "klest-test-wallpaper.png";
	write_file(path, PNG_2X2, sizeof(PNG_2X2));

	const float black[4] = {0.0f, 0.0f, 0.0f, 1.0f};
	struct klest_wallpaper wp;
	bool ok = klest_wallpaper_load(&wp, path, black);
	remove(path);

	assert(ok);
	assert(wp.width == 2 && wp.height == 2);
	assert(wp.pixels[0] == 0xFFFF0000U); /* red,  opaque */
	assert(wp.pixels[1] == 0xFF00FF00U); /* green, opaque */
	assert(wp.pixels[2] == 0xFF0000FFU); /* blue, opaque */
	assert(wp.pixels[3] == 0xFF808080U); /* white @50% over black -> grey */

	klest_wallpaper_free(&wp);
}

/* Non-images and missing/empty paths fail cleanly, leaving the struct zeroed so
 * the caller safely falls back to the solid colour. */
static void test_load_rejects_bad_input(void)
{
	const float bg[4] = {0.1f, 0.1f, 0.1f, 1.0f};
	struct klest_wallpaper wp;

	assert(!klest_wallpaper_load(&wp, NULL, bg));
	assert(wp.pixels == NULL);
	assert(!klest_wallpaper_load(&wp, "", bg));
	assert(!klest_wallpaper_load(&wp, "klest-no-such-file.png", bg));

	const char *path = "klest-test-not-a-png";
	write_file(path, "this is not a PNG", 17);
	bool ok = klest_wallpaper_load(&wp, path, bg);
	remove(path);
	assert(!ok);
	assert(wp.pixels == NULL);
}

int main(void)
{
	test_scale_identity();
	test_scale_cover_crops_center();
	test_scale_up_preserves_corners();
	test_scale_down_succeeds();
	test_scale_invalid_input();
	test_load_decodes_and_flattens_alpha();
	test_load_rejects_bad_input();
	return 0;
}
