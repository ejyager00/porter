// SPDX-License-Identifier: GPL-3.0-or-later
#include "config.h"

#define CONFIG_FILE "porter/porter.ini"

static const char *const known_keys[] = {
	"appearance/background",
	"appearance/css",
	"appearance/font",
	"appearance/form-output",
	"appearance/time-format",
	"appearance/date-format",
	"greeter/default-user",
	"greeter/default-session",
	"greeter/session-dirs",
	"greeter/state-dir",
	"greeter/login-shell",
	"lock/pam-service",
	NULL,
};

/* Expand a leading "~/" so config files can point into $HOME. */
static char *
expand_path(char *path)
{
	if (path == NULL || !g_str_has_prefix(path, "~/"))
		return path;
	char *expanded = g_build_filename(g_get_home_dir(), path + 2, NULL);
	g_free(path);
	return expanded;
}

static char *
get_string(GKeyFile *keyfile, const char *group, const char *key, const char *fallback)
{
	char *value = g_key_file_get_string(keyfile, group, key, NULL);
	if (value != NULL && *value == '\0')
		g_clear_pointer(&value, g_free);
	return value != NULL ? value : g_strdup(fallback);
}

static char **
get_path_list(GKeyFile *keyfile, const char *group, const char *key)
{
	g_auto(GStrv) raw = g_key_file_get_string_list(keyfile, group, key, NULL, NULL);
	if (raw == NULL)
		return NULL;
	g_autoptr(GPtrArray) paths = g_ptr_array_new_with_free_func(g_free);
	for (char **p = raw; *p != NULL; p++) {
		char *entry = g_strstrip(g_strdup(*p));
		if (*entry == '\0') {
			g_free(entry);
			continue;
		}
		g_ptr_array_add(paths, expand_path(entry));
	}
	if (paths->len == 0)
		return NULL;
	g_ptr_array_add(paths, NULL);
	return (char **)g_ptr_array_free(g_steal_pointer(&paths), FALSE);
}

static gboolean
get_boolean(GKeyFile *keyfile, const char *group, const char *key, gboolean fallback,
            GPtrArray *warnings)
{
	g_autoptr(GError) error = NULL;
	gboolean value = g_key_file_get_boolean(keyfile, group, key, &error);
	if (error == NULL)
		return value;
	if (g_error_matches(error, G_KEY_FILE_ERROR, G_KEY_FILE_ERROR_INVALID_VALUE))
		g_ptr_array_add(warnings, g_strdup_printf("[%s] %s: %s", group, key, error->message));
	return fallback;
}

static void
collect_unknown_keys(GKeyFile *keyfile, const char *path, GPtrArray *warnings)
{
	g_auto(GStrv) groups = g_key_file_get_groups(keyfile, NULL);
	for (char **group = groups; *group != NULL; group++) {
		g_auto(GStrv) keys = g_key_file_get_keys(keyfile, *group, NULL, NULL);
		for (char **key = keys; key != NULL && *key != NULL; key++) {
			g_autofree char *name = g_strdup_printf("%s/%s", *group, *key);
			if (!g_strv_contains(known_keys, name))
				g_ptr_array_add(warnings,
				                g_strdup_printf("%s: unknown key [%s] %s", path, *group, *key));
		}
	}
}

PorterConfig *
porter_config_load(const char *path, GError **error)
{
	g_autoptr(GKeyFile) keyfile = g_key_file_new();
	g_autofree char *loaded_path = NULL;

	if (path != NULL) {
		if (!g_key_file_load_from_file(keyfile, path, G_KEY_FILE_NONE, error))
			return NULL;
		loaded_path = g_strdup(path);
	} else {
		g_autoptr(GPtrArray) dirs = g_ptr_array_new();
		g_ptr_array_add(dirs, (gpointer)g_get_user_config_dir());
		for (const char *const *dir = g_get_system_config_dirs(); *dir != NULL; dir++)
			g_ptr_array_add(dirs, (gpointer)*dir);
		g_ptr_array_add(dirs, NULL);

		g_autoptr(GError) local_error = NULL;
		if (!g_key_file_load_from_dirs(keyfile, CONFIG_FILE,
		                               (const char **)dirs->pdata, &loaded_path,
		                               G_KEY_FILE_NONE, &local_error)) {
			if (!g_error_matches(local_error, G_KEY_FILE_ERROR, G_KEY_FILE_ERROR_NOT_FOUND)) {
				g_propagate_error(error, g_steal_pointer(&local_error));
				return NULL;
			}
		}
	}

	PorterConfig *config = g_new0(PorterConfig, 1);
	config->loaded_path = g_steal_pointer(&loaded_path);
	config->warnings = g_ptr_array_new_with_free_func(g_free);
	if (config->loaded_path != NULL)
		collect_unknown_keys(keyfile, config->loaded_path, config->warnings);

	config->background = expand_path(get_string(keyfile, "appearance", "background", NULL));
	config->css = expand_path(get_string(keyfile, "appearance", "css", NULL));
	config->font = get_string(keyfile, "appearance", "font", "Sans 11");
	config->form_output = get_string(keyfile, "appearance", "form-output", NULL);
	config->time_format = get_string(keyfile, "appearance", "time-format", "%H:%M");
	config->date_format = get_string(keyfile, "appearance", "date-format", "%A, %B %-d");
	config->default_user = get_string(keyfile, "greeter", "default-user", NULL);
	config->default_session = get_string(keyfile, "greeter", "default-session", NULL);
	config->session_dirs = get_path_list(keyfile, "greeter", "session-dirs");
	config->state_dir = expand_path(get_string(keyfile, "greeter", "state-dir", "/var/lib/porter"));
	config->login_shell = get_boolean(keyfile, "greeter", "login-shell", TRUE, config->warnings);
	config->pam_service = get_string(keyfile, "lock", "pam-service", "porter");
	return config;
}

void
porter_config_report(const PorterConfig *config)
{
	if (config->loaded_path != NULL)
		g_debug("config: %s", config->loaded_path);
	for (guint i = 0; i < config->warnings->len; i++)
		g_warning("%s", (const char *)g_ptr_array_index(config->warnings, i));
}

void
porter_config_free(PorterConfig *config)
{
	if (config == NULL)
		return;
	g_free(config->background);
	g_free(config->css);
	g_free(config->font);
	g_free(config->form_output);
	g_free(config->time_format);
	g_free(config->date_format);
	g_free(config->default_user);
	g_free(config->default_session);
	g_strfreev(config->session_dirs);
	g_free(config->state_dir);
	g_free(config->pam_service);
	g_free(config->loaded_path);
	if (config->warnings != NULL)
		g_ptr_array_unref(config->warnings);
	g_free(config);
}
