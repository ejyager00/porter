// SPDX-License-Identifier: GPL-3.0-or-later
#include "theme.h"

#include <gtk/gtk.h>

#define RESOURCE_PREFIX "/io/github/ejyager00/porter"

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
		g_autoptr(GtkCssProvider) user = gtk_css_provider_new();
		gtk_css_provider_load_from_path(user, config->css);
		gtk_style_context_add_provider_for_display(display, GTK_STYLE_PROVIDER(user),
		                                           GTK_STYLE_PROVIDER_PRIORITY_USER + 1);
	}
}
