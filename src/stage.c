// SPDX-License-Identifier: GPL-3.0-or-later
#include "stage.h"

struct _PorterStage {
	PorterForm *form;
	char *form_output;
	GdkPaintable *background;
	GHashTable *windows;     /* GdkMonitor* -> GtkWindow*, both borrowed */
	GtkWindow *form_window;  /* window currently hosting the form, or NULL */
	guint place_source;
};

static GtkWindow *
preferred_window(PorterStage *stage)
{
	GListModel *monitors = gdk_display_get_monitors(gdk_display_get_default());
	GtkWindow *first = NULL;

	for (guint i = 0; i < g_list_model_get_n_items(monitors); i++) {
		g_autoptr(GdkMonitor) monitor = g_list_model_get_item(monitors, i);
		GtkWindow *window = g_hash_table_lookup(stage->windows, monitor);
		if (window == NULL)
			continue;
		if (stage->form_output != NULL &&
		    g_strcmp0(gdk_monitor_get_connector(monitor), stage->form_output) == 0)
			return window;
		if (first == NULL)
			first = window;
	}
	return first;
}

static void
detach_form(PorterStage *stage)
{
	GtkWidget *widget = porter_form_get_widget(stage->form);
	GtkWidget *parent = gtk_widget_get_parent(widget);
	if (parent != NULL)
		gtk_overlay_remove_overlay(GTK_OVERLAY(parent), widget);
	stage->form_window = NULL;
}

static void
place_form(PorterStage *stage)
{
	GtkWindow *target = preferred_window(stage);
	if (target == stage->form_window)
		return;

	detach_form(stage);
	if (target == NULL)
		return;

	GtkOverlay *overlay = g_object_get_data(G_OBJECT(target), "porter-overlay");
	gtk_overlay_add_overlay(overlay, porter_form_get_widget(stage->form));
	stage->form_window = target;
	g_debug("form on %s", gdk_monitor_get_connector(g_object_get_data(G_OBJECT(target), "porter-monitor")));
	porter_form_focus(stage->form);
}

static gboolean
place_form_idle(gpointer data)
{
	PorterStage *stage = data;
	stage->place_source = 0;
	place_form(stage);
	return G_SOURCE_REMOVE;
}

/* A hotplugged monitor is announced before its connector name is known, so
 * the preferred monitor can only be recognized once this fires. */
static void
on_connector_changed(GdkMonitor *monitor, GParamSpec *pspec, PorterStage *stage)
{
	g_message("monitor connector is %s", gdk_monitor_get_connector(monitor));
	place_form(stage);
}

static void
on_window_destroy(GtkWidget *window, PorterStage *stage)
{
	GdkMonitor *monitor = g_object_get_data(G_OBJECT(window), "porter-monitor");
	g_signal_handlers_disconnect_by_func(monitor, on_connector_changed, stage);
	if (g_hash_table_lookup(stage->windows, monitor) == window)
		g_hash_table_remove(stage->windows, monitor);

	if (GTK_WINDOW(window) == stage->form_window) {
		/* Our own ref keeps the form alive while it's unparented. */
		detach_form(stage);
		if (stage->place_source == 0)
			stage->place_source = g_idle_add(place_form_idle, stage);
	}
}

static gboolean
on_window_key(GtkEventControllerKey *controller, guint keyval, guint keycode,
              GdkModifierType state, PorterStage *stage)
{
	GtkWidget *window = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(controller));
	if (GTK_WINDOW(window) == stage->form_window)
		return GDK_EVENT_PROPAGATE;
	return porter_form_handle_key(stage->form, keyval, state);
}

static void
on_window_map(GtkWidget *window, PorterStage *stage)
{
	if (GTK_WINDOW(window) == stage->form_window)
		porter_form_focus(stage->form);
}

PorterStage *
porter_stage_new(const PorterConfig *config, PorterForm *form)
{
	PorterStage *stage = g_new0(PorterStage, 1);
	stage->form = form;
	stage->form_output = g_strdup(config->form_output);
	stage->windows = g_hash_table_new(NULL, NULL);

	if (config->background != NULL) {
		g_autoptr(GError) error = NULL;
		GdkTexture *texture = gdk_texture_new_from_filename(config->background, &error);
		if (texture != NULL)
			stage->background = GDK_PAINTABLE(texture);
		else
			g_warning("background %s: %s", config->background, error->message);
	}
	return stage;
}

void
porter_stage_free(PorterStage *stage)
{
	if (stage == NULL)
		return;
	g_clear_handle_id(&stage->place_source, g_source_remove);

	/* Windows outliving the stage must not call back into it. */
	GHashTableIter iter;
	gpointer monitor, window;
	g_hash_table_iter_init(&iter, stage->windows);
	while (g_hash_table_iter_next(&iter, &monitor, &window)) {
		g_signal_handlers_disconnect_by_data(window, stage);
		g_signal_handlers_disconnect_by_data(monitor, stage);
	}

	g_hash_table_unref(stage->windows);
	g_clear_object(&stage->background);
	g_free(stage->form_output);
	g_free(stage);
}

GtkWindow *
porter_stage_add_monitor(PorterStage *stage, GdkMonitor *monitor)
{
	GtkWidget *window = gtk_window_new();
	gtk_widget_add_css_class(window, "porter");
	gtk_window_set_decorated(GTK_WINDOW(window), FALSE);
	gtk_window_set_title(GTK_WINDOW(window), "porter");

	GtkWidget *overlay = gtk_overlay_new();
	if (stage->background != NULL) {
		GtkWidget *picture = gtk_picture_new_for_paintable(stage->background);
		gtk_picture_set_content_fit(GTK_PICTURE(picture), GTK_CONTENT_FIT_COVER);
		gtk_picture_set_can_shrink(GTK_PICTURE(picture), TRUE);
		gtk_overlay_set_child(GTK_OVERLAY(overlay), picture);
	}
	gtk_window_set_child(GTK_WINDOW(window), overlay);

	g_object_set_data(G_OBJECT(window), "porter-overlay", overlay);
	g_object_set_data_full(G_OBJECT(window), "porter-monitor", g_object_ref(monitor), g_object_unref);
	g_signal_connect(window, "destroy", G_CALLBACK(on_window_destroy), stage);
	g_signal_connect(window, "map", G_CALLBACK(on_window_map), stage);
	g_signal_connect(monitor, "notify::connector", G_CALLBACK(on_connector_changed), stage);

	GtkEventController *keys = gtk_event_controller_key_new();
	g_signal_connect(keys, "key-pressed", G_CALLBACK(on_window_key), stage);
	gtk_widget_add_controller(window, keys);

	GtkWindow *previous = g_hash_table_lookup(stage->windows, monitor);
	if (previous != NULL)
		g_warning("monitor %s already has a window", gdk_monitor_get_connector(monitor));
	g_hash_table_insert(stage->windows, monitor, window);

	place_form(stage);
	return GTK_WINDOW(window);
}
