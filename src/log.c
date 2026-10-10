// SPDX-License-Identifier: GPL-3.0-or-later
#include "log.h"

#include <glib.h>
#include <glib/gstdio.h>
#include <errno.h>
#include <stdio.h>
#include <unistd.h>

#define MAX_SIZE (1024 * 1024)

static FILE *log_file;
static GMutex log_mutex;

static const char *
level_name(GLogLevelFlags level)
{
	if (level & G_LOG_LEVEL_ERROR)
		return "ERROR";
	if (level & G_LOG_LEVEL_CRITICAL)
		return "CRITICAL";
	if (level & G_LOG_LEVEL_WARNING)
		return "WARNING";
	if (level & G_LOG_LEVEL_MESSAGE)
		return "MESSAGE";
	if (level & G_LOG_LEVEL_INFO)
		return "INFO";
	return "DEBUG";
}

static GLogWriterOutput
writer(GLogLevelFlags level, const GLogField *fields, gsize n_fields, gpointer data)
{
	const char *domain = NULL;
	const char *message = NULL;
	for (gsize i = 0; i < n_fields; i++) {
		if (g_str_equal(fields[i].key, "GLIB_DOMAIN"))
			domain = fields[i].value;
		else if (g_str_equal(fields[i].key, "MESSAGE"))
			message = fields[i].value;
	}

	if (log_file != NULL && message != NULL &&
	    !g_log_writer_default_would_drop(level, domain)) {
		g_autoptr(GDateTime) now = g_date_time_new_now_local();
		g_autofree char *stamp = g_date_time_format(now, "%F %T.%f");
		g_mutex_lock(&log_mutex);
		fprintf(log_file, "%.23s [%d] %s %s: %s\n", stamp, getpid(), level_name(level),
		        domain != NULL ? domain : "-", message);
		fflush(log_file);
		g_mutex_unlock(&log_mutex);
	}
	return g_log_writer_default(level, fields, n_fields, data);
}

void
porter_log_init(const char *path)
{
	if (path != NULL) {
		g_autofree char *dir = g_path_get_dirname(path);
		g_mkdir_with_parents(dir, 0700);

		GStatBuf st;
		if (g_stat(path, &st) == 0 && st.st_size > MAX_SIZE) {
			g_autofree char *old = g_strconcat(path, ".old", NULL);
			g_rename(path, old);
		}

		log_file = g_fopen(path, "ae");
		if (log_file == NULL)
			g_printerr("porter: cannot open log %s: %s\n", path, g_strerror(errno));
	}
	g_log_set_writer_func(writer, NULL, NULL);
}
