// SPDX-License-Identifier: GPL-3.0-or-later
#include "sessions.h"

#include <string.h>

static void
session_free(PorterSession *session)
{
	g_free(session->id);
	g_free(session->name);
	g_free(session->exec);
	g_free(session->desktop_names);
	g_free(session);
}

/* TryExec= names a binary that must exist for the session to be offered. */
static gboolean
try_exec_ok(GKeyFile *keyfile)
{
	g_autofree char *try_exec = g_key_file_get_string(keyfile, G_KEY_FILE_DESKTOP_GROUP,
	                                                  G_KEY_FILE_DESKTOP_KEY_TRY_EXEC, NULL);
	if (try_exec == NULL || *try_exec == '\0')
		return TRUE;
	if (g_path_is_absolute(try_exec))
		return g_file_test(try_exec, G_FILE_TEST_IS_EXECUTABLE);
	g_autofree char *found = g_find_program_in_path(try_exec);
	return found != NULL;
}

static PorterSession *
load_session(const char *path, const char *id)
{
	g_autoptr(GKeyFile) keyfile = g_key_file_new();
	g_autoptr(GError) error = NULL;
	if (!g_key_file_load_from_file(keyfile, path, G_KEY_FILE_NONE, &error)) {
		g_warning("%s: %s", path, error->message);
		return NULL;
	}

	const char *group = G_KEY_FILE_DESKTOP_GROUP;
	if (g_key_file_get_boolean(keyfile, group, G_KEY_FILE_DESKTOP_KEY_HIDDEN, NULL) ||
	    g_key_file_get_boolean(keyfile, group, G_KEY_FILE_DESKTOP_KEY_NO_DISPLAY, NULL) ||
	    !try_exec_ok(keyfile))
		return NULL;

	g_autofree char *exec = g_key_file_get_string(keyfile, group, G_KEY_FILE_DESKTOP_KEY_EXEC, NULL);
	if (exec == NULL || *exec == '\0')
		return NULL;

	PorterSession *session = g_new0(PorterSession, 1);
	session->id = g_strdup(id);
	session->name = g_key_file_get_locale_string(keyfile, group, G_KEY_FILE_DESKTOP_KEY_NAME, NULL, NULL);
	if (session->name == NULL || *session->name == '\0') {
		g_free(session->name);
		session->name = g_strdup(id);
	}
	session->exec = g_steal_pointer(&exec);
	g_auto(GStrv) desktop_names = g_key_file_get_string_list(keyfile, group, "DesktopNames", NULL, NULL);
	if (desktop_names != NULL && desktop_names[0] != NULL)
		session->desktop_names = g_strjoinv(":", desktop_names);
	return session;
}

static void
scan_dir(const char *dir, GPtrArray *sessions, GHashTable *seen)
{
	g_autoptr(GDir) handle = g_dir_open(dir, 0, NULL);
	if (handle == NULL)
		return;

	const char *entry;
	while ((entry = g_dir_read_name(handle)) != NULL) {
		if (!g_str_has_suffix(entry, ".desktop"))
			continue;
		gsize id_len = strlen(entry) - strlen(".desktop");
		if (id_len == 0)
			continue;
		g_autofree char *id = g_strndup(entry, id_len);
		if (g_hash_table_contains(seen, id))
			continue;
		/* A hidden or broken entry still shadows later directories. */
		g_hash_table_add(seen, g_strdup(id));

		g_autofree char *path = g_build_filename(dir, entry, NULL);
		PorterSession *session = load_session(path, id);
		if (session != NULL)
			g_ptr_array_add(sessions, session);
	}
}

static int
compare_by_name(gconstpointer a, gconstpointer b)
{
	const PorterSession *sa = *(PorterSession *const *)a;
	const PorterSession *sb = *(PorterSession *const *)b;
	return g_utf8_collate(sa->name, sb->name);
}

GPtrArray *
porter_sessions_discover(const char *const *dirs)
{
	GPtrArray *sessions = g_ptr_array_new_with_free_func((GDestroyNotify)session_free);
	g_autoptr(GHashTable) seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);

	if (dirs != NULL) {
		for (const char *const *dir = dirs; *dir != NULL; dir++)
			scan_dir(*dir, sessions, seen);
	} else {
		for (const char *const *dir = g_get_system_data_dirs(); *dir != NULL; dir++) {
			g_autofree char *path = g_build_filename(*dir, "wayland-sessions", NULL);
			scan_dir(path, sessions, seen);
		}
	}

	g_ptr_array_sort(sessions, compare_by_name);
	return sessions;
}

const PorterSession *
porter_sessions_find(GPtrArray *sessions, const char *id)
{
	if (id == NULL)
		return NULL;
	for (guint i = 0; i < sessions->len; i++) {
		const PorterSession *session = g_ptr_array_index(sessions, i);
		if (g_str_equal(session->id, id))
			return session;
	}
	return NULL;
}

char *
porter_sessions_current_id(void)
{
	const char *desktop = g_getenv("XDG_SESSION_DESKTOP");
	if (desktop != NULL && *desktop != '\0')
		return g_ascii_strdown(desktop, -1);

	desktop = g_getenv("XDG_CURRENT_DESKTOP");
	if (desktop != NULL && *desktop != '\0') {
		g_auto(GStrv) parts = g_strsplit(desktop, ":", -1);
		for (char **p = parts; *p != NULL; p++) {
			if (**p != '\0')
				return g_ascii_strdown(*p, -1);
		}
	}
	return NULL;
}

/* Strip desktop-entry field codes (%f, %U, ...) from one already-split
 * argument; "%%" is a literal '%'. Sets @had_code if a field code was
 * removed, so a word that was only a field code (e.g. "%f") can be dropped. */
static char *
strip_arg_field_codes(const char *arg, gboolean *had_code)
{
	GString *out = g_string_new(NULL);
	*had_code = FALSE;
	for (const char *p = arg; *p != '\0'; p++) {
		if (*p != '%') {
			g_string_append_c(out, *p);
		} else if (p[1] == '%') {
			g_string_append_c(out, '%');
			p++;
		} else {
			*had_code = TRUE;
			if (p[1] != '\0')
				p++;
		}
	}
	return g_string_free(out, FALSE);
}

static gboolean
needs_shell_quote(const char *word)
{
	if (*word == '\0')
		return TRUE;
	for (const char *p = word; *p != '\0'; p++) {
		if (!g_ascii_isalnum(*p) && strchr("_@%+=:,./-", *p) == NULL)
			return TRUE;
	}
	return FALSE;
}

/* Shells that either reject "-l -c" (csh/tcsh) or don't follow POSIX
 * quoting/exec syntax. */
static gboolean
is_non_posix_shell(const char *shell)
{
	static const char *const non_posix[] = {
		"csh", "tcsh", "fish", "nu", "elvish", "xonsh", "pwsh", NULL,
	};
	g_autofree char *base = g_path_get_basename(shell);
	return g_strv_contains(non_posix, base);
}

char **
porter_session_command(const PorterSession *session, const char *shell, GError **error)
{
	g_auto(GStrv) raw = NULL;
	if (!g_shell_parse_argv(session->exec, NULL, &raw, error))
		return NULL;

	g_autoptr(GPtrArray) words = g_ptr_array_new_with_free_func(g_free);
	for (char **p = raw; *p != NULL; p++) {
		gboolean had_code = FALSE;
		char *clean = strip_arg_field_codes(*p, &had_code);
		if (had_code && *clean == '\0') {
			g_free(clean);
			continue;
		}
		g_ptr_array_add(words, clean);
	}
	if (words->len == 0) {
		g_set_error(error, G_SHELL_ERROR, G_SHELL_ERROR_EMPTY_STRING,
		            "Exec= is empty after removing field codes");
		return NULL;
	}

	if (shell == NULL) {
		g_ptr_array_add(words, NULL);
		return (char **)g_ptr_array_free(g_steal_pointer(&words), FALSE);
	}

	if (is_non_posix_shell(shell)) {
		g_message("login shell %s is not POSIX-compatible; using /bin/sh instead", shell);
		shell = "/bin/sh";
	}

	g_autoptr(GString) exec_cmd = g_string_new("exec");
	for (guint i = 0; i < words->len; i++) {
		const char *word = g_ptr_array_index(words, i);
		g_string_append_c(exec_cmd, ' ');
		if (needs_shell_quote(word)) {
			g_autofree char *quoted = g_shell_quote(word);
			g_string_append(exec_cmd, quoted);
		} else {
			g_string_append(exec_cmd, word);
		}
	}

	char **argv = g_new0(char *, 5);
	argv[0] = g_strdup(shell);
	argv[1] = g_strdup("-l");
	argv[2] = g_strdup("-c");
	argv[3] = g_string_free(g_steal_pointer(&exec_cmd), FALSE);
	return argv;
}
