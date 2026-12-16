// SPDX-License-Identifier: GPL-3.0-or-later
#include "greet.h"

#include <gtk/gtk.h>
#include <errno.h>
#include <gtk4-layer-shell.h>
#include <pwd.h>
#include <stdlib.h>
#include <string.h>

#include "config.h"
#include "form.h"
#include "greetd.h"
#include "log.h"
#include "power.h"
#include "sessions.h"
#include "stage.h"
#include "theme.h"

#define STATE_FILE "state.ini"
#define STATE_GROUP "last"

/* The request a response belongs to. */
typedef enum {
	STEP_IDLE,
	STEP_CREATE,  /* create_session */
	STEP_RESPOND, /* post_auth_message_response */
	STEP_START,   /* start_session */
	STEP_CANCEL,  /* cancel_session after a failure */
} Step;

typedef struct {
	const PorterConfig *config;
	GMainLoop *loop;
	GCancellable *cancellable;
	PorterGreetd *greetd;
	PorterForm *form;
	PorterStage *stage;
	int status;

	/* The login attempt in flight. */
	Step step;
	char *user;
	char *password;      /* wiped once sent */
	const PorterSession *session;
	char *pam_error;     /* last PAM error text, shown if authentication fails */
	const char *failure; /* message for the form once cancel_session returns */

	gboolean power_busy; /* a logind request is in flight */
} Greet;

static void
quit(Greet *greet, int status)
{
	greet->status = status;
	g_main_loop_quit(greet->loop);
}

static void
forget_password(Greet *greet)
{
	if (greet->password != NULL)
		explicit_bzero(greet->password, strlen(greet->password));
	g_clear_pointer(&greet->password, g_free);
}

static void
end_attempt(Greet *greet)
{
	forget_password(greet);
	g_clear_pointer(&greet->user, g_free);
	g_clear_pointer(&greet->pam_error, g_free);
	greet->session = NULL;
	greet->failure = NULL;
	greet->step = STEP_IDLE;
}

/* state */

/* A key that's missing or empty is unset. */
static char *
get_state(GKeyFile *keyfile, const char *key)
{
	char *value = g_key_file_get_string(keyfile, STATE_GROUP, key, NULL);
	if (value != NULL && *g_strstrip(value) == '\0')
		g_clear_pointer(&value, g_free);
	return value;
}

static char *
state_path(const PorterConfig *config)
{
	return g_build_filename(config->state_dir, STATE_FILE, NULL);
}

static void
load_state(const PorterConfig *config, char **user, char **session)
{
	g_autofree char *path = state_path(config);
	g_autoptr(GKeyFile) keyfile = g_key_file_new();
	g_autoptr(GError) error = NULL;
	if (!g_key_file_load_from_file(keyfile, path, G_KEY_FILE_NONE, &error)) {
		if (!g_error_matches(error, G_FILE_ERROR, G_FILE_ERROR_NOENT))
			g_warning("%s: %s", path, error->message);
		return;
	}
	*user = get_state(keyfile, "user");
	*session = get_state(keyfile, "session");
}

static void
save_state(const PorterConfig *config, const char *user, const char *session)
{
	g_autofree char *path = state_path(config);
	g_autoptr(GKeyFile) keyfile = g_key_file_new();
	g_key_file_set_string(keyfile, STATE_GROUP, "user", user);
	g_key_file_set_string(keyfile, STATE_GROUP, "session", session);

	g_autoptr(GError) error = NULL;
	/* 0700 like the log beside it: greet.log can hold mistyped names. */
	if (g_mkdir_with_parents(config->state_dir, 0700) != 0 ||
	    !g_key_file_save_to_file(keyfile, path, &error))
		g_warning("can't remember the last login in %s: %s", path,
		          error != NULL ? error->message : g_strerror(errno));
}

/* greetd conversation */

static void on_response(GObject *source, GAsyncResult *result, gpointer data);

static void
send_request(Greet *greet, Step step, JsonObject *request)
{
	greet->step = step;
	porter_greetd_request_async(greet->greetd, request, greet->cancellable, on_response, greet);
}

static JsonObject *
new_request(const char *type)
{
	JsonObject *request = json_object_new();
	json_object_set_string_member(request, "type", type);
	return request;
}

/* Abandon the attempt; the form shows @message once greetd confirms. */
static void
cancel(Greet *greet, const char *message)
{
	greet->failure = message;
	forget_password(greet);
	g_autoptr(JsonObject) request = new_request("cancel_session");
	send_request(greet, STEP_CANCEL, request);
}

/* Answer the pending auth message; @response is NULL or the password. */
static void
respond(Greet *greet, const char *response)
{
	greet->step = STEP_RESPOND;
	porter_greetd_respond_async(greet->greetd, response, greet->cancellable, on_response, greet);
}

static const char *
login_shell(const char *user)
{
	struct passwd *pw = getpwnam(user);
	if (pw == NULL || pw->pw_shell == NULL || *pw->pw_shell == '\0')
		return "/bin/sh";
	return pw->pw_shell;
}

static void
start_session(Greet *greet)
{
	const PorterSession *session = greet->session;
	g_autoptr(GError) error = NULL;
	g_auto(GStrv) argv = porter_session_command(
		session, greet->config->login_shell ? login_shell(greet->user) : NULL, &error);
	if (argv == NULL) {
		g_warning("session %s: Exec=%s: %s", session->id, session->exec, error->message);
		cancel(greet, "This session can't be started.");
		return;
	}
	/* greetd doesn't exec cmd as an argv: it joins the elements with spaces
	 * and runs the result with /bin/sh -c (greetd 0.10, session/worker.rs).
	 * Quote each word so sh splits it back into this argv. */
	g_autoptr(JsonObject) request = new_request("start_session");
	JsonArray *cmd = json_array_new();
	g_autoptr(GString) command = g_string_new(NULL);
	for (char **arg = argv; *arg != NULL; arg++) {
		g_autofree char *quoted = g_shell_quote(*arg);
		json_array_add_string_element(cmd, quoted);
		g_string_append_printf(command, "%s%s", command->len > 0 ? " " : "", quoted);
	}
	json_object_set_array_member(request, "cmd", cmd);
	g_message("starting session %s for %s: %s", session->id, greet->user, command->str);

	JsonArray *env = json_array_new();
	json_array_add_string_element(env, "XDG_SESSION_TYPE=wayland");
	g_autofree char *desktop = g_strconcat("XDG_SESSION_DESKTOP=", session->id, NULL);
	json_array_add_string_element(env, desktop);
	if (session->desktop_names != NULL) {
		g_autofree char *current = g_strconcat("XDG_CURRENT_DESKTOP=", session->desktop_names, NULL);
		json_array_add_string_element(env, current);
	}
	json_object_set_array_member(request, "env", env);
	send_request(greet, STEP_START, request);
}

static void
on_auth_message(Greet *greet, JsonObject *response)
{
	const char *type = json_object_get_string_member_with_default(response, "auth_message_type", "");
	const char *text = json_object_get_string_member_with_default(response, "auth_message", "");

	if (g_str_equal(type, "secret") || g_str_equal(type, "visible")) {
		/* One password per attempt, and only for a hidden prompt (a
		 * visible one may echo or log its answer); anything more (OTP, a
		 * second factor) needs a conversation this form can't hold. */
		if (greet->password == NULL || g_str_equal(type, "visible")) {
			g_message("unsupported %s login prompt for %s: %s", type, greet->user, text);
			cancel(greet, "This account needs a login prompt porter doesn't support.");
			return;
		}
		g_autofree char *password = g_steal_pointer(&greet->password);
		respond(greet, password);
		explicit_bzero(password, strlen(password));
		return;
	}

	/* info or error: show it and carry on. Only an error explains a
	 * failure; an info banner ("Last login: ...") doesn't. */
	g_autofree char *message = g_strstrip(g_strdup(text));
	g_message("pam %s: %s", type, message);
	if (*message != '\0') {
		porter_form_show_message(greet->form, message);
		if (g_str_equal(type, "error")) {
			g_free(greet->pam_error);
			greet->pam_error = g_steal_pointer(&message);
		}
	}
	respond(greet, NULL);
}

static void
on_error(Greet *greet, JsonObject *response)
{
	const char *type = json_object_get_string_member_with_default(response, "error_type", "");
	const char *description = json_object_get_string_member_with_default(response, "description", "");
	g_message("login failed for %s: %s (%s)", greet->user, description, type);

	if (g_str_equal(type, "auth_error"))
		cancel(greet, greet->pam_error != NULL ? greet->pam_error : "Incorrect password.");
	else if (greet->step == STEP_START)
		cancel(greet, "The session couldn't be started.");
	else
		cancel(greet, "Login failed.");
}

static void
on_response(GObject *source, GAsyncResult *result, gpointer data)
{
	Greet *greet = data;
	g_autoptr(GError) error = NULL;
	g_autoptr(JsonObject) response = porter_greetd_request_finish(greet->greetd, result, &error);
	if (response == NULL) {
		if (!g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
			g_critical("greetd: %s", error->message);
			quit(greet, EXIT_FAILURE);
		}
		return;
	}

	const char *type = json_object_get_string_member_with_default(response, "type", "");
	Step step = greet->step;

	if (step == STEP_CANCEL) {
		/* The failure message outlives end_attempt() only as a copy. */
		g_autofree char *message = g_strdup(greet->failure);
		end_attempt(greet);
		porter_form_fail(greet->form, message);
		return;
	}

	if (g_str_equal(type, "success")) {
		if (step == STEP_START) {
			g_message("session started");
			porter_form_clear_password(greet->form);
			save_state(greet->config, greet->user, greet->session->id);
			quit(greet, EXIT_SUCCESS);
		} else {
			/* Authenticated (with or without a prompt). */
			forget_password(greet);
			start_session(greet);
		}
	} else if (g_str_equal(type, "auth_message")) {
		on_auth_message(greet, response);
	} else if (g_str_equal(type, "error")) {
		on_error(greet, response);
	} else {
		g_warning("greetd sent an unexpected response type '%s'", type);
		cancel(greet, "Login failed.");
	}
}

static void
on_submit(PorterForm *form, const char *user, const char *password,
          const PorterSession *session, gpointer data)
{
	Greet *greet = data;
	if (session == NULL) {
		porter_form_fail(form, "No session to start.");
		return;
	}
	end_attempt(greet);
	greet->user = g_strdup(user);
	greet->password = g_strdup(password);
	greet->session = session;
	g_message("logging in %s (session %s)", user, session->id);

	g_autoptr(JsonObject) request = new_request("create_session");
	json_object_set_string_member(request, "username", user);
	send_request(greet, STEP_CREATE, request);
}

/* power */

static void
on_power_done(PorterPowerAction action, const GError *error, gpointer data)
{
	Greet *greet = data;
	greet->power_busy = FALSE;
	porter_form_set_power_busy(greet->form, FALSE);
	if (error != NULL) {
		g_warning("%s: %s", porter_power_label(action), error->message);
		porter_form_show_message(greet->form, porter_power_failed_message(action));
	}
}

static void
on_power(PorterForm *form, PorterPowerAction action, gpointer data)
{
	Greet *greet = data;
	/* A double click must not fire two logind requests. */
	if (greet->power_busy)
		return;
	greet->power_busy = TRUE;
	porter_form_set_power_busy(greet->form, TRUE);
	porter_form_show_message(greet->form, NULL);
	porter_power_request(action, greet->cancellable, on_power_done, greet);
}

static void
on_power_available(PorterPowerAction action, gboolean available, gpointer data)
{
	Greet *greet = data;
	porter_form_set_power_sensitive(greet->form, action, available);
}

/* monitors */

/* Only the form's surface takes the keyboard, so typing always lands in
 * the form whatever monitor the pointer is on. */
static void
set_keyboard(GtkWindow *window, gboolean hosts_form)
{
	gtk_layer_set_keyboard_mode(window, hosts_form ? GTK_LAYER_SHELL_KEYBOARD_MODE_EXCLUSIVE
	                                               : GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
}

static void
on_form_host(GtkWindow *window, gboolean hosts_form, gpointer data)
{
	/* A new window is set up by add_monitor() after the stage places
	 * the form in it. */
	if (gtk_layer_is_layer_window(window))
		set_keyboard(window, hosts_form);
}

static void
add_monitor(Greet *greet, GdkMonitor *monitor)
{
	g_message("monitor %s: adding surface", porter_monitor_name(monitor));
	GtkWindow *window = porter_stage_add_monitor(greet->stage, monitor);
	gtk_layer_init_for_window(window);
	gtk_layer_set_namespace(window, "porter");
	gtk_layer_set_layer(window, GTK_LAYER_SHELL_LAYER_OVERLAY);
	gtk_layer_set_monitor(window, monitor);
	gtk_layer_set_anchor(window, GTK_LAYER_SHELL_EDGE_TOP, TRUE);
	gtk_layer_set_anchor(window, GTK_LAYER_SHELL_EDGE_BOTTOM, TRUE);
	gtk_layer_set_anchor(window, GTK_LAYER_SHELL_EDGE_LEFT, TRUE);
	gtk_layer_set_anchor(window, GTK_LAYER_SHELL_EDGE_RIGHT, TRUE);
	gtk_layer_set_exclusive_zone(window, -1);
	set_keyboard(window, porter_stage_get_form_window(greet->stage) == window);
	/* The surface goes when its monitor does. */
	g_signal_connect_object(monitor, "invalidate", G_CALLBACK(gtk_window_destroy), window,
	                        G_CONNECT_SWAPPED);
	gtk_window_present(window);
}

static void
on_monitors_changed(GListModel *monitors, guint position, guint removed, guint added, Greet *greet)
{
	for (guint i = 0; i < added; i++) {
		g_autoptr(GdkMonitor) monitor = g_list_model_get_item(monitors, position + i);
		add_monitor(greet, monitor);
	}
}

int
porter_greet_main(int argc, char **argv)
{
	g_autofree char *config_path = NULL;
	g_autofree char *log_path = NULL;
	const GOptionEntry entries[] = {
		{ "config", 'c', 0, G_OPTION_ARG_FILENAME, &config_path, "Config file", "FILE" },
		{ "log-file", 0, 0, G_OPTION_ARG_FILENAME, &log_path,
		  "Log file (default STATE-DIR/greet.log)", "FILE" },
		{ NULL },
	};
	g_autoptr(GOptionContext) context = g_option_context_new("- run as the greetd greeter");
	g_option_context_add_main_entries(context, entries, NULL);
	g_autoptr(GError) error = NULL;
	if (!g_option_context_parse(context, &argc, &argv, &error)) {
		g_printerr("porter greet: %s\n", error->message);
		return EXIT_FAILURE;
	}
	g_set_prgname("porter"); /* main() set "porter greet" for --help */
	if (argc > 1) {
		g_printerr("porter greet: unexpected argument '%s'\n", argv[1]);
		return EXIT_FAILURE;
	}

	g_autoptr(PorterConfig) config = porter_config_load(config_path, &error);
	if (config == NULL) {
		g_printerr("porter greet: %s\n", error->message);
		return EXIT_FAILURE;
	}
	if (log_path == NULL)
		log_path = g_build_filename(config->state_dir, "greet.log", NULL);
	porter_log_init(log_path);
	g_message("porter greet starting");
	/* The log's location depends on the config, so its warnings wait. */
	porter_config_report(config);

	const char *socket_path = g_getenv("GREETD_SOCK");
	if (socket_path == NULL || *socket_path == '\0') {
		g_critical("GREETD_SOCK is not set; porter greet must be started by greetd");
		return EXIT_FAILURE;
	}
	g_autoptr(PorterGreetd) greetd = porter_greetd_connect(socket_path, &error);
	if (greetd == NULL) {
		g_critical("greetd: %s: %s", socket_path, error->message);
		return EXIT_FAILURE;
	}

	/* Same renderer as the lock screen, so text renders identically. */
	g_setenv("GSK_RENDERER", "cairo", FALSE);

	if (!gtk_init_check()) {
		g_critical("cannot open the Wayland display");
		return EXIT_FAILURE;
	}
	if (!gtk_layer_is_supported()) {
		g_critical("the compositor doesn't support wlr-layer-shell");
		return EXIT_FAILURE;
	}
	porter_theme_load(config);

	g_autoptr(GPtrArray) sessions = porter_sessions_discover((const char *const *)config->session_dirs);
	g_autofree char *last_user = NULL;
	g_autofree char *last_session = NULL;
	load_state(config, &last_user, &last_session);
	const char *user = last_user != NULL ? last_user : config->default_user;
	const char *session = last_session != NULL ? last_session : config->default_session;
	g_message("%u sessions; preselecting user %s, session %s", sessions->len,
	          user != NULL ? user : "(none)", session != NULL ? session : "(none)");

	Greet greet = {
		.config = config,
		.loop = g_main_loop_new(NULL, FALSE),
		.cancellable = g_cancellable_new(),
		.greetd = greetd,
		.status = EXIT_FAILURE,
	};
	greet.form = porter_form_new(PORTER_MODE_GREET, config, sessions, user, session);
	porter_form_set_handlers(greet.form, on_submit, on_power, &greet);
	greet.stage = porter_stage_new(config, greet.form);
	porter_stage_set_host_func(greet.stage, on_form_host, &greet);
	porter_power_query(greet.cancellable, on_power_available, &greet);

	GListModel *monitors = gdk_display_get_monitors(gdk_display_get_default());
	on_monitors_changed(monitors, 0, 0, g_list_model_get_n_items(monitors), &greet);
	g_signal_connect(monitors, "items-changed", G_CALLBACK(on_monitors_changed), &greet);

	g_main_loop_run(greet.loop);

	g_signal_handlers_disconnect_by_data(monitors, &greet);
	g_cancellable_cancel(greet.cancellable);
	end_attempt(&greet);
	porter_stage_free(greet.stage);
	porter_form_free(greet.form);
	g_object_unref(greet.cancellable);
	g_main_loop_unref(greet.loop);
	g_message("porter greet exiting (%d)", greet.status);
	return greet.status;
}
