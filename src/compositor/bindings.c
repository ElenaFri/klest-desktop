/* Klest — compositor keybinding decisions (see bindings.h).
 *
 * Pure lookup only: no wlroots, no server state. input.c owns the effects
 * (spawning, focusing, workspace calls), which keeps this module unit-testable
 * and the binding contract — the shortcuts documented in INSTALL.md — explicit.
 */

#include "compositor/bindings.h"

#include <stdio.h>
#include <string.h>

#include "compositor/workspace.h"
#include "config/config.h"

bool klest_bindings_workspace(uint32_t modifiers, const char *key_name,
	struct klest_binding *out)
{
	*out = (struct klest_binding){0};
	if ((modifiers & KLEST_MOD_ALT) == 0 || key_name == NULL) {
		return false;
	}

	/* Raw key names for the digits 1..4 on the main row. */
	static const char *const key_names[KLEST_WORKSPACE_COUNT] = {
		"AE01", "AE02", "AE03", "AE04",
	};
	for (uint32_t i = 0; i < KLEST_WORKSPACE_COUNT; i++) {
		if (strcmp(key_name, key_names[i]) != 0) {
			continue;
		}
		out->workspace = i;
		out->action = (modifiers & KLEST_MOD_SHIFT) != 0 ?
			KLEST_ACTION_MOVE_FOCUSED_TO_WORKSPACE :
			KLEST_ACTION_ACTIVATE_WORKSPACE;
		return true;
	}
	return false;
}

/* The Alt-gated action table. The static initializer is also the fallback:
 * without klest_bindings_init() (or with a NULL config), the documented
 * built-in shortcuts apply. Resolution order = declaration order, so a key
 * mapped to several actions always resolves to the first one. */
static const struct {
	xkb_keysym_t sym;
	enum klest_action action;
} default_table[] = {
	{ XKB_KEY_Escape,        KLEST_ACTION_QUIT },
	{ XKB_KEY_Return,        KLEST_ACTION_SPAWN_TERMINAL },
	{ XKB_KEY_space,         KLEST_ACTION_SPAWN_LAUNCHER },
	{ XKB_KEY_F9,            KLEST_ACTION_MINIMIZE_FOCUSED },
	{ XKB_KEY_F10,           KLEST_ACTION_TOGGLE_MAXIMIZE_FOCUSED },
	{ XKB_KEY_F1,            KLEST_ACTION_CYCLE_FOCUS },
};

/* Configured keysyms. Statically initialized with the built-in defaults so
 * the compositor (and the contract tests) see the documented shortcuts before
 * or without klest_bindings_init(), which rebuilds the array from the config.
 * Keep this list aligned with default_table above. */
static xkb_keysym_t action_syms[] = {
	XKB_KEY_Escape,
	XKB_KEY_Return,
	XKB_KEY_space,
	XKB_KEY_F9,
	XKB_KEY_F10,
	XKB_KEY_F1,
};

/* Parses one configured keysym name over the default for `index`.
 * An empty name disables the binding; an unparseable name keeps the built-in
 * default (warn and carry on, per the ADR 0007 contract). */
static void apply_key(const char *name, size_t index, const char *what)
{
	if (name == NULL || name[0] == '\0') {
		action_syms[index] = XKB_KEY_NoSymbol;
		return;
	}
	xkb_keysym_t sym = xkb_keysym_from_name(name, XKB_KEYSYM_CASE_INSENSITIVE);
	if (sym == XKB_KEY_NoSymbol) {
		fprintf(stderr, "klest: config: unknown key name '%s' for %s, "
			"keeping the default\n", name, what);
		sym = default_table[index].sym;
	}
	action_syms[index] = sym;
}

bool klest_bindings_init(const struct klest_config *cfg)
{
	/* Always rebuild from the defaults: init(NULL) restores them, and a
	 * reload re-applies the whole overlay. */
	for (size_t i = 0; i < sizeof(default_table) / sizeof(default_table[0]); i++) {
		action_syms[i] = default_table[i].sym;
	}
	if (cfg == NULL) {
		return true;
	}
	apply_key(cfg->quit_key, 0, "quit_key");
	apply_key(cfg->terminal_key, 1, "terminal_key");
	apply_key(cfg->launcher_key, 2, "launcher_key");
	apply_key(cfg->minimize_key, 3, "minimize_key");
	apply_key(cfg->maximize_key, 4, "maximize_key");
	apply_key(cfg->cycle_focus_key, 5, "cycle_focus_key");
	return true;
}

bool klest_bindings_action(xkb_keysym_t sym, struct klest_binding *out)
{
	for (size_t i = 0; i < sizeof(default_table) / sizeof(default_table[0]); i++) {
		if (action_syms[i] != XKB_KEY_NoSymbol && action_syms[i] == sym) {
			out->action = default_table[i].action;
			out->workspace = 0;
			return true;
		}
	}
	return false;
}
