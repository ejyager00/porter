// SPDX-License-Identifier: GPL-3.0-or-later
#define _GNU_SOURCE /* pipe2 */
#include "lock.h"

#include <errno.h>
#include <fcntl.h>
#include <glib-unix.h>
#include <gtk/gtk.h>
#include <gtk4-session-lock.h>
#include <stdlib.h>
#include <unistd.h>

#include "auth.h"
#include "config.h"
#include "form.h"
#include "log.h"
#include "power.h"
#include "sessions.h"
#include "stage.h"
#include "theme.h"

/* Bytes the daemonized child sends its waiting parent. */
#define READY_LOCKED 'L'
#define READY_ALREADY_LOCKED 'A'

typedef struct {
	const PorterConfig *config;
	const char *pam_service;
	const char *pam_confdir;
	GMainLoop *loop;
	GCancellable *cancellable;
	GtkSessionLockInstance *instance;
	PorterForm *form;
	PorterStage *stage;
	int ready_fd; /* write end of the daemonize pipe, or -1 */
	/* ::failed can fire inside gtk_session_lock_instance_lock(), before the
	 * loop runs, and g_main_loop_run() forgets an earlier quit. */
	gboolean finished;
	gboolean unlocking;  /* unlock requested (password or SIGUSR1) */
	gboolean power_busy; /* a logind request is in flight */
} Lock;

static void
finish(Lock *lock)
{
	lock->finished = TRUE;
	g_main_loop_quit(lock->loop);
}

static void
notify_parent(Lock *lock, char status)
{
	if (lock->ready_fd < 0)
		return;
	ssize_t n;
	do
		n = write(lock->ready_fd, &status, 1);
	while (n < 0 && errno == EINTR);
	close(lock->ready_fd);
	lock->ready_fd = -1;
}

/* Fork before GTK starts any threads. The parent waits until the child has
 * the lock (or learns it's already locked) and exits, so "porter lock -f"
 * returns only once the screen is locked. Returns the pipe's write end in
 * the child. */
static int
daemonize(void)
{
	int fds[2];
	if (pipe2(fds, O_CLOEXEC) != 0) {
		g_printerr("porter lock: pipe: %s\n", g_strerror(errno));
		exit(EXIT_FAILURE);
	}

	pid_t pid = fork();
	if (pid < 0) {
		g_printerr("porter lock: fork: %s\n", g_strerror(errno));
		exit(EXIT_FAILURE);
	}
	if (pid > 0) {
		close(fds[1]);
		char status = 0;
		ssize_t n;
		do
			n = read(fds[0], &status, 1);
		while (n < 0 && errno == EINTR);
		if (n == 1 && status == READY_ALREADY_LOCKED)
			g_printerr("porter lock: the session is already locked\n");
		_exit(n == 1 ? EXIT_SUCCESS : EXIT_FAILURE);
	}

	close(fds[0]);
	/* With stdin/stdout/stderr closed by our caller, the pipe can have
	 * landed on 0-2, where the dup2()s below would replace it. */
	if (fds[1] <= STDERR_FILENO) {
		int moved = fcntl(fds[1], F_DUPFD_CLOEXEC, STDERR_FILENO + 1);
		if (moved < 0)
			_exit(EXIT_FAILURE); /* the parent reads EOF and fails */
		close(fds[1]);
		fds[1] = moved;
	}
	setsid();
	int null = open("/dev/null", O_RDWR);
	if (null >= 0) {
		dup2(null, STDIN_FILENO);
		dup2(null, STDOUT_FILENO);
		dup2(null, STDERR_FILENO);
		/* It may itself be one of 0-2 if that was closed. */
		if (null > STDERR_FILENO)
			close(null);
	}
	return fds[1];
}

/* The only way the lock is released: the password, or SIGUSR1. */
static void
unlock(Lock *lock)
{
	if (lock->unlocking)
		return;
	lock->unlocking = TRUE;
	/* Drop a PAM check or logind call still in flight; their callbacks
	 * must not touch the form while it's torn down. */
	g_cancellable_cancel(lock->cancellable);
	porter_form_clear_password(lock->form);
	gtk_session_lock_instance_unlock(lock->instance);
}

static void
on_auth_done(GObject *source, GAsyncResult *result, gpointer data)
{
	Lock *lock = data;
	g_autoptr(GError) error = NULL;
	gboolean ok = porter_auth_pam_finish(result, &error);
	if (lock->unlocking || g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
		return;
	if (ok)
		unlock(lock);
	else
		porter_form_fail(lock->form, error->message);
}

static void
on_submit(PorterForm *form, const char *user, const char *password,
          const PorterSession *session, gpointer data)
{
	Lock *lock = data;
	porter_auth_pam_async(lock->pam_service, lock->pam_confdir, user, password,
	                      lock->cancellable, on_auth_done, lock);
}

static void
on_power_done(PorterPowerAction action, const GError *error, gpointer data)
{
	Lock *lock = data;
	lock->power_busy = FALSE;
	porter_form_set_power_busy(lock->form, FALSE);
	if (error != NULL) {
		g_warning("%s: %s", porter_power_label(action), error->message);
		porter_form_show_message(lock->form, porter_power_failed_message(action));
	}
}

static void
on_power(PorterForm *form, PorterPowerAction action, gpointer data)
{
	Lock *lock = data;
	/* A second click must not suspend again right after waking. */
	if (lock->power_busy)
		return;
	lock->power_busy = TRUE;
	porter_form_set_power_busy(lock->form, TRUE);
	porter_form_show_message(lock->form, NULL);
	porter_power_request(action, lock->cancellable, on_power_done, lock);
}

static void
on_power_available(PorterPowerAction action, gboolean available, gpointer data)
{
	Lock *lock = data;
	porter_form_set_power_sensitive(lock->form, action, available);
}

static void
on_monitor(GtkSessionLockInstance *instance, GdkMonitor *monitor, Lock *lock)
{
	g_message("monitor %s: adding lock surface", porter_monitor_name(monitor));
	GtkWindow *window = porter_stage_add_monitor(lock->stage, monitor);
	/* Presents the window; don't present it ourselves. */
	gtk_session_lock_instance_assign_window_to_monitor(instance, window, monitor);
}

static void
on_locked(GtkSessionLockInstance *instance, Lock *lock)
{
	g_message("locked");
	notify_parent(lock, READY_LOCKED);
}

static void
on_failed(GtkSessionLockInstance *instance, Lock *lock)
{
	/* The compositor refuses a second lock while one is held, so this
	 * means some locker (maybe another porter) already has the screen. */
	g_message("lock refused: the session is already locked");
	notify_parent(lock, READY_ALREADY_LOCKED);
	finish(lock);
}

static void
on_unlocked(GtkSessionLockInstance *instance, Lock *lock)
{
	g_message("unlocked");
	finish(lock);
}

static gboolean
on_sigusr1(gpointer data)
{
	Lock *lock = data;
	g_message("SIGUSR1: unlocking");
	unlock(lock);
	return G_SOURCE_CONTINUE;
}

static char *
default_log_path(void)
{
	return g_build_filename(g_get_user_state_dir(), "porter", "lock.log", NULL);
}

int
porter_lock_main(int argc, char **argv)
{
	g_autofree char *config_path = NULL;
	g_autofree char *pam_service = NULL;
	g_autofree char *pam_confdir = NULL;
	g_autofree char *log_path = NULL;
	gboolean daemonize_flag = FALSE;
	const GOptionEntry entries[] = {
		{ "config", 'c', 0, G_OPTION_ARG_FILENAME, &config_path, "Config file", "FILE" },
		{ "daemonize", 'f', 0, G_OPTION_ARG_NONE, &daemonize_flag,
		  "Detach once the screen is locked", NULL },
		{ "pam-service", 0, 0, G_OPTION_ARG_STRING, &pam_service,
		  "PAM service (overrides lock.pam-service)", "NAME" },
		{ "pam-confdir", 0, G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_FILENAME, &pam_confdir,
		  "Read the PAM service from DIR (testing)", "DIR" },
		{ "log-file", 0, 0, G_OPTION_ARG_FILENAME, &log_path,
		  "Log file (default $XDG_STATE_HOME/porter/lock.log)", "FILE" },
		{ NULL },
	};
	g_autoptr(GOptionContext) context = g_option_context_new("- lock the session");
	g_option_context_add_main_entries(context, entries, NULL);
	g_autoptr(GError) error = NULL;
	if (!g_option_context_parse(context, &argc, &argv, &error)) {
		g_printerr("porter lock: %s\n", error->message);
		return EXIT_FAILURE;
	}
	g_set_prgname("porter"); /* main() set "porter lock" for --help */
	if (argc > 1) {
		g_printerr("porter lock: unexpected argument '%s'\n", argv[1]);
		return EXIT_FAILURE;
	}

	g_autoptr(PorterConfig) config = porter_config_load(config_path, &error);
	if (config == NULL) {
		g_printerr("porter lock: %s\n", error->message);
		return EXIT_FAILURE;
	}
	if (log_path == NULL)
		log_path = default_log_path();

	Lock lock = {
		.config = config,
		.pam_service = pam_service != NULL ? pam_service : config->pam_service,
		.pam_confdir = pam_confdir,
		.ready_fd = daemonize_flag ? daemonize() : -1,
	};

	/* Open the log after daemonize() so stdio redirection can't touch it
	 * and we don't fork with an open FILE. */
	porter_log_init(log_path);
	porter_config_report(config);
	g_message("porter lock starting (pam service %s)", lock.pam_service);

	/* GL/Vulkan state can be upset across GPU suspend/resume; the lock
	 * screen is static, so render on the CPU unless told otherwise. */
	g_setenv("GSK_RENDERER", "cairo", FALSE);

	if (!gtk_init_check()) {
		g_critical("cannot open the Wayland display");
		return EXIT_FAILURE;
	}
	if (!gtk_session_lock_is_supported()) {
		g_critical("the compositor doesn't support ext-session-lock-v1");
		return EXIT_FAILURE;
	}
	porter_theme_load(config);

	g_autoptr(GPtrArray) sessions = porter_sessions_discover((const char *const *)config->session_dirs);
	g_autofree char *session_id = porter_sessions_current_id();

	lock.loop = g_main_loop_new(NULL, FALSE);
	lock.cancellable = g_cancellable_new();
	lock.form = porter_form_new(PORTER_MODE_LOCK, config, sessions, g_get_user_name(), session_id);
	porter_form_set_handlers(lock.form, on_submit, on_power, &lock);
	lock.stage = porter_stage_new(config, lock.form);

	lock.instance = gtk_session_lock_instance_new();
	g_signal_connect(lock.instance, "monitor", G_CALLBACK(on_monitor), &lock);
	g_signal_connect(lock.instance, "locked", G_CALLBACK(on_locked), &lock);
	g_signal_connect(lock.instance, "failed", G_CALLBACK(on_failed), &lock);
	g_signal_connect(lock.instance, "unlocked", G_CALLBACK(on_unlocked), &lock);
	guint sigusr1 = g_unix_signal_add(SIGUSR1, on_sigusr1, &lock);

	if (!gtk_session_lock_instance_lock(lock.instance) && !lock.finished)
		on_failed(lock.instance, &lock);
	/* Only after the lock is requested: nothing may delay that. */
	if (!lock.finished)
		porter_power_query(lock.cancellable, on_power_available, &lock);
	if (!lock.finished)
		g_main_loop_run(lock.loop);

	/* Make sure the compositor has seen unlock_and_destroy before the
	 * connection closes; otherwise it treats the lock as abandoned. */
	gdk_display_sync(gdk_display_get_default());

	g_source_remove(sigusr1);
	g_cancellable_cancel(lock.cancellable);
	porter_stage_free(lock.stage);
	porter_form_free(lock.form);
	g_object_unref(lock.instance);
	g_object_unref(lock.cancellable);
	g_main_loop_unref(lock.loop);
	g_message("porter lock exiting");
	return EXIT_SUCCESS;
}
