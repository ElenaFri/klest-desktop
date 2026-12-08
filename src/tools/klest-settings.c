/*
 * Klest Settings — a small GTK 4 tool to edit Klest's configuration (ADR 0005).
 *
 * It reads and writes the same TOML file the compositor loads (ADR 0007), using
 * the shared `klest_config` module. GTK lives only here: it is not a dependency
 * of the compositor, which keeps the core lean.
 */

#include <gtk/gtk.h>

#include <stdio.h>
#include <string.h>

#include "config/config.h"

struct klest_settings {
	char path[4096];
	GtkWindow *window;
	GtkColorDialogButton *color;
	GtkEntry *wallpaper;
	GtkSpinButton *rate;
	GtkSpinButton *delay;
	GtkEntry *layout;
	GtkEntry *variant;
	GtkEntry *model;
	GtkEntry *options;
	GtkEntry *terminal;
	GtkEntry *launcher;
	GtkLabel *status;
};

static void on_save(GtkButton *button, gpointer data)
{
	(void)button;
	struct klest_settings *s = data;

	struct klest_config cfg;
	/* Load the existing file so fields the UI does not edit (e.g. the
	 * autostart list or keybindings) survive the save; falls back to
	 * defaults if absent. */
	klest_config_load(&cfg, s->path);

	const GdkRGBA *rgba = gtk_color_dialog_button_get_rgba(s->color);
	cfg.background_color[0] = rgba->red;
	cfg.background_color[1] = rgba->green;
	cfg.background_color[2] = rgba->blue;
	cfg.background_color[3] = rgba->alpha;

	snprintf(cfg.background_image, sizeof(cfg.background_image), "%s",
		gtk_editable_get_text(GTK_EDITABLE(s->wallpaper)));

	cfg.keyboard_repeat_rate = gtk_spin_button_get_value_as_int(s->rate);
	cfg.keyboard_repeat_delay = gtk_spin_button_get_value_as_int(s->delay);

	snprintf(cfg.keyboard_layout, sizeof(cfg.keyboard_layout), "%s",
		gtk_editable_get_text(GTK_EDITABLE(s->layout)));
	snprintf(cfg.keyboard_variant, sizeof(cfg.keyboard_variant), "%s",
		gtk_editable_get_text(GTK_EDITABLE(s->variant)));
	snprintf(cfg.keyboard_model, sizeof(cfg.keyboard_model), "%s",
		gtk_editable_get_text(GTK_EDITABLE(s->model)));
	snprintf(cfg.keyboard_options, sizeof(cfg.keyboard_options), "%s",
		gtk_editable_get_text(GTK_EDITABLE(s->options)));

	const char *term = gtk_editable_get_text(GTK_EDITABLE(s->terminal));
	snprintf(cfg.terminal, sizeof(cfg.terminal), "%s", term);

	const char *launch = gtk_editable_get_text(GTK_EDITABLE(s->launcher));
	snprintf(cfg.launcher, sizeof(cfg.launcher), "%s", launch);

	if (klest_config_save(&cfg, s->path)) {
		char msg[4200];
		snprintf(msg, sizeof(msg), "Saved to %s", s->path);
		gtk_label_set_text(s->status, msg);
	} else {
		gtk_label_set_text(s->status, "Save failed — see the terminal for details.");
	}
}

/* Adds a "label: widget" row to `grid` at `row`. */
static void attach_row(GtkGrid *grid, int row, const char *label, GtkWidget *widget)
{
	GtkWidget *lbl = gtk_label_new(label);
	gtk_widget_set_halign(lbl, GTK_ALIGN_START);
	gtk_widget_set_hexpand(widget, TRUE);
	gtk_grid_attach(grid, lbl, 0, row, 1, 1);
	gtk_grid_attach(grid, widget, 1, row, 1, 1);
}

/* Puts the picked file into the wallpaper entry. */
static void on_wallpaper_open(GObject *source, GAsyncResult *result,
	gpointer data)
{
	GFile *file = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(source),
		result, NULL);
	if (file != NULL) {
		char *path = g_file_get_path(file);
		gtk_editable_set_text(GTK_EDITABLE(data),
			path != NULL ? path : "");
		g_free(path);
		g_object_unref(file);
	}
}

static void on_browse_wallpaper(GtkButton *button, gpointer data)
{
	(void)button;
	struct klest_settings *s = data;

	GtkFileDialog *dialog = gtk_file_dialog_new();
	gtk_file_dialog_set_title(dialog, "Choose a wallpaper");
	GtkFileFilter *images = gtk_file_filter_new();
	gtk_file_filter_set_name(images, "Images");
	gtk_file_filter_add_mime_type(images, "image/png");
	gtk_file_filter_add_mime_type(images, "image/jpeg");
	GListStore *filters = g_list_store_new(GTK_TYPE_FILE_FILTER);
	g_list_store_append(filters, images);
	gtk_file_dialog_set_filters(dialog, G_LIST_MODEL(filters));
	g_object_unref(filters);
	/* The entry stays editable, so any path can be typed and cleared. */
	gtk_file_dialog_open(dialog, s->window, NULL, on_wallpaper_open,
		s->wallpaper);
	g_object_unref(dialog);
}

static void activate(GtkApplication *app, gpointer data)
{
	struct klest_settings *s = data;

	struct klest_config cfg;
	klest_config_load(&cfg, NULL);
	if (!klest_config_default_path(s->path, sizeof(s->path))) {
		snprintf(s->path, sizeof(s->path), "config.toml");
	}

	GtkWidget *window = gtk_application_window_new(app);
	gtk_window_set_title(GTK_WINDOW(window), "Klest Settings");
	gtk_window_set_default_size(GTK_WINDOW(window), 460, -1);
	s->window = GTK_WINDOW(window);

	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
	gtk_widget_set_margin_top(box, 16);
	gtk_widget_set_margin_bottom(box, 16);
	gtk_widget_set_margin_start(box, 16);
	gtk_widget_set_margin_end(box, 16);
	gtk_window_set_child(GTK_WINDOW(window), box);

	GtkWidget *grid = gtk_grid_new();
	gtk_grid_set_row_spacing(GTK_GRID(grid), 10);
	gtk_grid_set_column_spacing(GTK_GRID(grid), 12);
	gtk_box_append(GTK_BOX(box), grid);

	/* Background colour. */
	GdkRGBA initial = {
		cfg.background_color[0], cfg.background_color[1],
		cfg.background_color[2], cfg.background_color[3],
	};
	GtkColorDialog *dialog = gtk_color_dialog_new();
	GtkWidget *color = gtk_color_dialog_button_new(dialog);
	gtk_color_dialog_button_set_rgba(GTK_COLOR_DIALOG_BUTTON(color), &initial);
	s->color = GTK_COLOR_DIALOG_BUTTON(color);
	attach_row(GTK_GRID(grid), 0, "Background colour", color);

	/* Wallpaper (empty keeps the solid colour above). */
	GtkWidget *wallpaper = gtk_entry_new();
	gtk_editable_set_text(GTK_EDITABLE(wallpaper), cfg.background_image);
	gtk_entry_set_placeholder_text(GTK_ENTRY(wallpaper),
		"PNG/JPEG path — empty for the solid colour");
	s->wallpaper = GTK_ENTRY(wallpaper);
	GtkWidget *browse = gtk_button_new_with_label("Browse\u2026");
	g_signal_connect(browse, "clicked", G_CALLBACK(on_browse_wallpaper), s);
	GtkWidget *wallpaper_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
	gtk_box_append(GTK_BOX(wallpaper_row), wallpaper);
	gtk_box_append(GTK_BOX(wallpaper_row), browse);
	attach_row(GTK_GRID(grid), 1, "Wallpaper", wallpaper_row);

	/* Keyboard repeat rate. */
	GtkWidget *rate = gtk_spin_button_new_with_range(1, 1000, 1);
	gtk_spin_button_set_value(GTK_SPIN_BUTTON(rate), cfg.keyboard_repeat_rate);
	s->rate = GTK_SPIN_BUTTON(rate);
	attach_row(GTK_GRID(grid), 2, "Key repeat rate (/s)", rate);

	/* Keyboard repeat delay. */
	GtkWidget *delay = gtk_spin_button_new_with_range(1, 60000, 10);
	gtk_spin_button_set_value(GTK_SPIN_BUTTON(delay), cfg.keyboard_repeat_delay);
	s->delay = GTK_SPIN_BUTTON(delay);
	attach_row(GTK_GRID(grid), 3, "Key repeat delay (ms)", delay);

	/* XKB keymap selection; empty fields keep the system default. */
	GtkWidget *layout = gtk_entry_new();
	gtk_editable_set_text(GTK_EDITABLE(layout), cfg.keyboard_layout);
	gtk_entry_set_placeholder_text(GTK_ENTRY(layout), "e.g. fr");
	s->layout = GTK_ENTRY(layout);
	attach_row(GTK_GRID(grid), 4, "Keyboard layout", layout);

	GtkWidget *variant = gtk_entry_new();
	gtk_editable_set_text(GTK_EDITABLE(variant), cfg.keyboard_variant);
	gtk_entry_set_placeholder_text(GTK_ENTRY(variant), "e.g. azerty");
	s->variant = GTK_ENTRY(variant);
	attach_row(GTK_GRID(grid), 5, "Keyboard variant", variant);

	GtkWidget *model = gtk_entry_new();
	gtk_editable_set_text(GTK_EDITABLE(model), cfg.keyboard_model);
	gtk_entry_set_placeholder_text(GTK_ENTRY(model), "e.g. pc105");
	s->model = GTK_ENTRY(model);
	attach_row(GTK_GRID(grid), 6, "Keyboard model", model);

	GtkWidget *options = gtk_entry_new();
	gtk_editable_set_text(GTK_EDITABLE(options), cfg.keyboard_options);
	gtk_entry_set_placeholder_text(GTK_ENTRY(options),
		"e.g. ctrl:nocaps");
	s->options = GTK_ENTRY(options);
	attach_row(GTK_GRID(grid), 7, "Keyboard options", options);

	/* Terminal command (Alt+Return). */
	GtkWidget *terminal = gtk_entry_new();
	gtk_editable_set_text(GTK_EDITABLE(terminal), cfg.terminal);
	gtk_entry_set_placeholder_text(GTK_ENTRY(terminal), "e.g. foot");
	s->terminal = GTK_ENTRY(terminal);
	attach_row(GTK_GRID(grid), 8, "Terminal (Alt+Return)", terminal);

	/* Launcher command (Alt+Space). */
	GtkWidget *launcher = gtk_entry_new();
	gtk_editable_set_text(GTK_EDITABLE(launcher), cfg.launcher);
	gtk_entry_set_placeholder_text(GTK_ENTRY(launcher), "e.g. klest-launcher");
	s->launcher = GTK_ENTRY(launcher);
	attach_row(GTK_GRID(grid), 9, "Launcher (Alt+Space)", launcher);

	/* Save button + status line. */
	GtkWidget *save = gtk_button_new_with_label("Save");
	gtk_widget_add_css_class(save, "suggested-action");
	gtk_widget_set_halign(save, GTK_ALIGN_END);
	g_signal_connect(save, "clicked", G_CALLBACK(on_save), s);
	gtk_box_append(GTK_BOX(box), save);

	GtkWidget *status = gtk_label_new("");
	gtk_widget_set_halign(status, GTK_ALIGN_START);
	gtk_widget_add_css_class(status, "dim-label");
	s->status = GTK_LABEL(status);
	gtk_box_append(GTK_BOX(box), status);

	gtk_window_present(GTK_WINDOW(window));
}

int main(int argc, char *argv[])
{
	struct klest_settings s = {0};

	GtkApplication *app =
		gtk_application_new("org.klest.Settings", G_APPLICATION_DEFAULT_FLAGS);
	g_signal_connect(app, "activate", G_CALLBACK(activate), &s);
	int status = g_application_run(G_APPLICATION(app), argc, argv);
	g_object_unref(app);
	return status;
}
