// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <glib.h>

typedef struct {
	/* [appearance] */
	char *background;      /* image path, NULL for a plain color */
	char *css;             /* extra CSS file, loaded after the built-in theme */
	char *font;            /* Pango font description, e.g. "DejaVu Sans 11" */
	char *form_output;     /* connector name (e.g. HDMI-A-3), NULL = first */
	char *time_format;     /* g_date_time_format() strings */
	char *date_format;

	/* [greeter] */
	char *default_user;
	char *default_session; /* session id, i.e. desktop file name sans .desktop */
	char **session_dirs;   /* NULL = $XDG_DATA_DIRS/wayland-sessions */
	char *state_dir;       /* where the last user/session is remembered */
	gboolean login_shell;  /* start sessions through the user's login shell */

	/* [lock] */
	char *pam_service;

	/* Deferred diagnostics, emitted by porter_config_report() once the log
	 * is open. */
	char *loaded_path;
	GPtrArray *warnings;
} PorterConfig;

/* Load @path, or when @path is NULL the first porter/porter.ini found in
 * $XDG_CONFIG_HOME then $XDG_CONFIG_DIRS. No file found is not an error:
 * defaults are returned. */
PorterConfig *porter_config_load(const char *path, GError **error);
/* Emit any warnings collected while loading @config (call after
 * porter_log_init()). */
void porter_config_report(const PorterConfig *config);
void porter_config_free(PorterConfig *config);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(PorterConfig, porter_config_free)
