// SPDX-License-Identifier: GPL-3.0-or-later
#include "theme.h"

#include <errno.h>
#include <glib/gstdio.h>
#include <gtk/gtk.h>
#include <unistd.h>

#define RESOURCE_PREFIX "/io/github/ejyager00/porter"

static void
on_css_error(GtkCssProvider *provider, GtkCssSection *section, GError *error, gpointer data)
{
	const char *path = data;
	const GtkCssLocation *loc = gtk_css_section_get_start_location(section);
	g_warning("css %s:%" G_GSIZE_FORMAT ":%" G_GSIZE_FORMAT ": %s", path,
	          loc->lines + 1, loc->line_bytes + 1, error->message);
}

void
porter_theme_load(const PorterConfig *config)
{
	GdkDisplay *display = gdk_display_get_default();

	g_object_set(gtk_settings_get_for_display(display),
	             "gtk-theme-name", "Default",
	             "gtk-icon-theme-name", "hicolor",
	             "gtk-font-name", config->font,
#if GTK_CHECK_VERSION(4, 20, 0)
	             "gtk-interface-color-scheme", GTK_INTERFACE_COLOR_SCHEME_DARK,
#else
	             "gtk-application-prefer-dark-theme", TRUE,
#endif
	             NULL);

	gtk_icon_theme_add_resource_path(gtk_icon_theme_get_for_display(display),
	                                 RESOURCE_PREFIX "/icons");

	g_autoptr(GtkCssProvider) builtin = gtk_css_provider_new();
	gtk_css_provider_load_from_resource(builtin, RESOURCE_PREFIX "/porter.css");
	gtk_style_context_add_provider_for_display(display, GTK_STYLE_PROVIDER(builtin),
	                                           GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);

	if (config->css != NULL) {
		if (g_access(config->css, R_OK) != 0) {
			g_warning("css %s: %s", config->css, g_strerror(errno));
			return;
		}
		g_autoptr(GtkCssProvider) user = gtk_css_provider_new();
		gulong handler = g_signal_connect(user, "parsing-error", G_CALLBACK(on_css_error),
		                                  config->css);
		gtk_css_provider_load_from_path(user, config->css);
		g_signal_handler_disconnect(user, handler);
		gtk_style_context_add_provider_for_display(display, GTK_STYLE_PROVIDER(user),
		                                           GTK_STYLE_PROVIDER_PRIORITY_USER + 1);
	}
}
