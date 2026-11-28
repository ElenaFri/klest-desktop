/* Klest — wallpaper decoding and scaling for klest-background. */

#ifndef KLEST_COMPONENTS_WALLPAPER_H
#define KLEST_COMPONENTS_WALLPAPER_H

#include <stdbool.h>
#include <stdint.h>

/*
 * A decoded, fully opaque image. `pixels` holds width*height ARGB8888 words
 * (0xAARRGGBB, alpha always 0xFF): any source transparency is flattened against
 * a background colour at load time, which matches the opaque background surface.
 */
struct klest_wallpaper {
	uint32_t *pixels;
	uint32_t width;
	uint32_t height;
};

/*
 * Loads a PNG from `path` and composites it over `background` (RGBA, 0..1) so
 * the result is opaque. On success fills `wp` (caller must free with
 * klest_wallpaper_free) and returns true. Returns false if the file cannot be
 * read or decoded, leaving `wp` zeroed.
 */
bool klest_wallpaper_load(struct klest_wallpaper *wp, const char *path,
	const float background[4]);

/*
 * Scales the wallpaper to exactly `width` x `height`, preserving aspect ratio by
 * covering the target and centre-cropping the overflow (bilinear sampling).
 * Returns a freshly allocated width*height ARGB8888 buffer the caller must
 * free, or NULL on invalid input or allocation failure.
 */
uint32_t *klest_wallpaper_scale_cover(const struct klest_wallpaper *wp,
	uint32_t width, uint32_t height);

/* Releases the pixels owned by `wp` and zeroes it. Safe on a zeroed struct. */
void klest_wallpaper_free(struct klest_wallpaper *wp);

#endif /* KLEST_COMPONENTS_WALLPAPER_H */
