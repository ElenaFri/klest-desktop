/* Klest — runtime configuration (ADR 0007). */

#ifndef KLEST_CONFIG_CONFIG_H
#define KLEST_CONFIG_CONFIG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Maximum number of autostart commands, and the length of each. */
#define KLEST_AUTOSTART_MAX 16
#define KLEST_AUTOSTART_CMD_MAX 256

/*
 * Klest's configuration contract (ADR 0007):
 *   - Built-in defaults make Klest work out of the box, with no config file.
 *   - A TOML file overlays only the keys it sets; everything else stays default.
 *   - A missing file is not an error; a malformed file logs a warning and the
 *     defaults are kept, so the compositor always starts.
 */
struct klest_config {
	float background_color[4];     /* RGBA, 0..1 (opaque by default) */
	char background_image[4096];   /* wallpaper path; "" uses the solid colour */
	int32_t keyboard_repeat_rate;  /* key repeats per second */
	int32_t keyboard_repeat_delay; /* delay before repeat, milliseconds */
	/* xkb keymap selection; "" on a field keeps the xkb/system default. */
	char keyboard_layout[128];     /* e.g. "us", "fr", "de,fr" */
	char keyboard_variant[128];    /* e.g. "", "dvorak", "azerty" */
	char keyboard_model[128];      /* e.g. "", "pc105" */
	char keyboard_options[256];    /* e.g. "", "ctrl:nocaps,grp:alt_shift_toggle" */
	char terminal[256];            /* command spawned on Alt+Return; "" disables */
	char launcher[256];            /* command spawned on Alt+Space; "" disables */
	/* Keybinding keys, as xkb keysym names ("Escape", "F9", "q"...). These
	 * name the Alt-modified keys for the compositor actions; the Alt gate is
	 * fixed. An empty value disables that binding. Resolution order: quit,
	 * terminal, launcher, minimize, maximize, cycle focus. */
	char quit_key[24];
	char terminal_key[24];
	char launcher_key[24];
	char minimize_key[24];
	char maximize_key[24];
	char cycle_focus_key[24];
	/* Commands launched once the compositor is up (ADR 0009 components). */
	char autostart[KLEST_AUTOSTART_MAX][KLEST_AUTOSTART_CMD_MAX];
	size_t autostart_count;
};

/* Fills `cfg` with Klest's built-in defaults. */
void klest_config_set_defaults(struct klest_config *cfg);

/*
 * Loads configuration into `cfg`, starting from the built-in defaults and
 * overlaying any keys present in the TOML file.
 *
 * If `path` is NULL, the default location is resolved (see
 * klest_config_default_path). A missing file is not an error: `cfg` keeps the
 * defaults and true is returned. On a parse error, `cfg` is left filled with
 * defaults and false is returned.
 */
bool klest_config_load(struct klest_config *cfg, const char *path);

/*
 * Resolves Klest's default config file path into `buf` (capacity `cap`):
 *   $KLEST_CONFIG, else $XDG_CONFIG_HOME/klest/config.toml,
 *   else $HOME/.config/klest/config.toml.
 * Returns false if none could be determined or `buf` is too small.
 */
bool klest_config_default_path(char *buf, size_t cap);

/*
 * Parses a "#rrggbb" or "#rrggbbaa" colour string into `out` (RGBA, 0..1).
 * Missing alpha defaults to 1.0. Returns false on malformed input.
 */
bool klest_config_parse_color(const char *hex, float out[4]);

/*
 * Formats an RGBA colour (0..1) into `buf` as "#rrggbb", or "#rrggbbaa" when the
 * alpha channel is not fully opaque. `cap` must be at least 10. Returns false if
 * `buf` is too small.
 */
bool klest_config_format_color(const float rgba[4], char *buf, size_t cap);

/*
 * Writes `cfg` to a TOML file at `path` (or the default location when `path` is
 * NULL), creating parent directories as needed. Returns false on error.
 */
bool klest_config_save(const struct klest_config *cfg, const char *path);

#endif /* KLEST_CONFIG_CONFIG_H */
