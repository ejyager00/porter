// SPDX-License-Identifier: GPL-3.0-or-later
#include "log.h"

#include <errno.h>
#include <fcntl.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

#define MAX_SIZE (1024 * 1024)

static char *log_path;
static FILE *log_file;
static goffset log_size;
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

/* Open @path with 0600 permissions so logs aren't world-readable. */
static FILE *
open_log(const char *path, goffset *size_out)
{
	int fd = open(path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
	if (fd < 0)
		return NULL;
	/* Keep the log off fds 0-2 so closed stdio never collides with it. */
	if (fd <= STDERR_FILENO) {
		int moved = fcntl(fd, F_DUPFD_CLOEXEC, STDERR_FILENO + 1);
		int saved = errno;
		close(fd);
		if (moved < 0) {
			errno = saved;
			return NULL;
		}
		fd = moved;
	}
	struct stat st;
	*size_out = fstat(fd, &st) == 0 ? st.st_size : 0;
	FILE *f = fdopen(fd, "a");
	if (f == NULL) {
		int saved = errno;
		close(fd);
		errno = saved;
	}
	return f;
}

static void
rotate_locked(void)
{
	if (log_path == NULL)
		return;
	if (log_file != NULL) {
		fclose(log_file);
		log_file = NULL;
	}
	g_autofree char *old = g_strconcat(log_path, ".old", NULL);
	g_rename(log_path, old);
	log_file = open_log(log_path, &log_size);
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

	if (message != NULL && !g_log_writer_default_would_drop(level, domain)) {
		g_autoptr(GDateTime) now = g_date_time_new_now_local();
		g_autofree char *stamp = g_date_time_format(now, "%F %T.%f");
		g_mutex_lock(&log_mutex);
		if (log_file != NULL) {
			if (log_size > MAX_SIZE)
				rotate_locked();
			if (log_file != NULL) {
				int n = fprintf(log_file, "%.23s [%d] %s %s: %s\n", stamp, getpid(),
				                level_name(level), domain != NULL ? domain : "-", message);
				if (n > 0)
					log_size += n;
				fflush(log_file);
			}
		}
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

		g_mutex_lock(&log_mutex);
		g_free(log_path);
		log_path = g_strdup(path);
		GStatBuf st;
		if (g_stat(path, &st) == 0 && st.st_size > MAX_SIZE) {
			g_autofree char *old = g_strconcat(path, ".old", NULL);
			g_rename(path, old);
		}
		if (log_file != NULL)
			fclose(log_file);
		log_file = open_log(path, &log_size);
		if (log_file == NULL)
			g_printerr("porter: cannot open log %s: %s\n", path, g_strerror(errno));
		g_mutex_unlock(&log_mutex);
	}
	g_log_set_writer_func(writer, NULL, NULL);
}
