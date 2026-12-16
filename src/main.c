// SPDX-License-Identifier: GPL-3.0-or-later
#include <gtk/gtk.h>
#include <stdlib.h>

#include "config.h"
#include "form.h"
#include "greet.h"
#include "lock.h"
#include "sessions.h"
#include "stage.h"
#include "theme.h"

static const char usage[] =
	"Usage: porter COMMAND [OPTION…]\n"
	"\n"
	"Commands:\n"
	"  greet     Run as the greetd greeter\n"
	"  lock      Lock the session\n"
	"  preview   Show the UI with fake authentication, for development\n"
	"\n"
	"Run 'porter COMMAND --help' for a command's options.\n";

/* preview */

typedef struct {
	GMainLoop *loop;
	PorterForm *form;
	PorterMode mode;
	gboolean fail;
	char *user;
	char *session;
	guint auth_source;
} Preview;

static gboolean
preview_finish_auth(gpointer data)
{
	Preview *preview = data;
	preview->auth_source = 0;
	if (preview->fail) {
		porter_form_fail(preview->form, "Incorrect password.");
	} else {
		if (preview->mode == PORTER_MODE_GREET)
			g_print("preview: would start '%s' as %s\n",
			        preview->session != NULL ? preview->session : "(none)", preview->user);
		else
			g_print("preview: would unlock for %s\n", preview->user);
		g_main_loop_quit(preview->loop);
	}
	g_clear_pointer(&preview->user, g_free);
	g_clear_pointer(&preview->session, g_free);
	return G_SOURCE_REMOVE;
}

static void
preview_submit(PorterForm *form, const char *user, const char *password,
               const PorterSession *session, gpointer data)
{
	Preview *preview = data;
	g_clear_handle_id(&preview->auth_source, g_source_remove);
	g_free(preview->user);
	g_free(preview->session);
	preview->fail = g_str_equal(password, "wrong");
	preview->user = g_strdup(user);
	preview->session = session != NULL ? g_strdup(session->exec) : NULL;
	preview->auth_source = g_timeout_add(700, preview_finish_auth, preview);
}

static void
preview_power(PorterForm *form, PorterPowerAction action, gpointer data)
{
	g_print("preview: power action '%s'\n", porter_power_label(action));
}

static gboolean
preview_key(GtkEventControllerKey *controller, guint keyval, guint keycode,
            GdkModifierType state, Preview *preview)
{
	if (keyval != GDK_KEY_Escape)
		return GDK_EVENT_PROPAGATE;
	g_main_loop_quit(preview->loop);
	return GDK_EVENT_STOP;
}

static gboolean
preview_close(GtkWindow *window, Preview *preview)
{
	g_main_loop_quit(preview->loop);
	return FALSE;
}

static void
preview_show(Preview *preview, GtkWindow *window)
{
	/* Capture phase: Escape quits before the stage's key forwarding sees it. */
	GtkEventController *keys = gtk_event_controller_key_new();
	gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
	g_signal_connect(keys, "key-pressed", G_CALLBACK(preview_key), preview);
	gtk_widget_add_controller(GTK_WIDGET(window), keys);
	g_signal_connect(window, "close-request", G_CALLBACK(preview_close), preview);
	gtk_window_present(window);
}

static int
cmd_preview(int argc, char **argv)
{
	g_autofree char *config_path = NULL;
	g_autofree char *as = NULL;
	gboolean fullscreen = FALSE;
	const GOptionEntry entries[] = {
		{ "config", 'c', 0, G_OPTION_ARG_FILENAME, &config_path, "Config file", "FILE" },
		{ "as", 0, 0, G_OPTION_ARG_STRING, &as, "Mode to imitate: greet (default) or lock", "MODE" },
		{ "fullscreen", 'f', 0, G_OPTION_ARG_NONE, &fullscreen, "One fullscreen window per monitor", NULL },
		{ NULL },
	};
	g_autoptr(GOptionContext) context = g_option_context_new("- show the UI with fake authentication");
	g_option_context_add_main_entries(context, entries, NULL);
	g_autoptr(GError) error = NULL;
	if (!g_option_context_parse(context, &argc, &argv, &error)) {
		g_printerr("porter preview: %s\n", error->message);
		return EXIT_FAILURE;
	}
	g_set_prgname("porter"); /* main() set "porter preview" for --help */
	if (argc > 1) {
		g_printerr("porter preview: unexpected argument '%s'\n", argv[1]);
		return EXIT_FAILURE;
	}

	PorterMode mode;
	if (as == NULL || g_str_equal(as, "greet")) {
		mode = PORTER_MODE_GREET;
	} else if (g_str_equal(as, "lock")) {
		mode = PORTER_MODE_LOCK;
	} else {
		g_printerr("porter preview: --as must be greet or lock\n");
		return EXIT_FAILURE;
	}

	g_autoptr(PorterConfig) config = porter_config_load(config_path, &error);
	if (config == NULL) {
		g_printerr("porter: %s\n", error->message);
		return EXIT_FAILURE;
	}
	porter_config_report(config);

	if (!gtk_init_check()) {
		g_printerr("porter preview: cannot open the display\n");
		return EXIT_FAILURE;
	}
	porter_theme_load(config);

	GListModel *monitors = gdk_display_get_monitors(gdk_display_get_default());
	guint available = g_list_model_get_n_items(monitors);
	if (available == 0) {
		g_printerr("porter preview: no monitors found\n");
		return EXIT_FAILURE;
	}

	g_autoptr(GPtrArray) sessions = porter_sessions_discover((const char *const *)config->session_dirs);
	g_autofree char *session_id = mode == PORTER_MODE_LOCK ? porter_sessions_current_id()
	                                                       : g_strdup(config->default_session);
	const char *user = mode == PORTER_MODE_LOCK ? g_get_user_name() : config->default_user;

	Preview preview = { .loop = g_main_loop_new(NULL, FALSE), .mode = mode };
	preview.form = porter_form_new(mode, config, sessions, user, session_id);
	porter_form_set_handlers(preview.form, preview_submit, preview_power, &preview);
	PorterStage *stage = porter_stage_new(config, preview.form);

	guint n_monitors = fullscreen ? available : 1;
	for (guint i = 0; i < n_monitors; i++) {
		g_autoptr(GdkMonitor) monitor = g_list_model_get_item(monitors, i);
		GtkWindow *window = porter_stage_add_monitor(stage, monitor);
		if (fullscreen)
			gtk_window_fullscreen_on_monitor(window, monitor);
		else
			gtk_window_set_default_size(window, 1280, 800);
		preview_show(&preview, window);
	}

	g_main_loop_run(preview.loop);

	g_clear_handle_id(&preview.auth_source, g_source_remove);
	g_clear_pointer(&preview.user, g_free);
	g_clear_pointer(&preview.session, g_free);
	porter_stage_free(stage);
	porter_form_free(preview.form);
	g_main_loop_unref(preview.loop);
	return EXIT_SUCCESS;
}

int
main(int argc, char **argv)
{
	if (argc < 2 || g_str_equal(argv[1], "--help") || g_str_equal(argv[1], "-h")) {
		g_print("%s", usage);
		return argc < 2 ? EXIT_FAILURE : EXIT_SUCCESS;
	}

	const char *command = argv[1];
	/* Hand the subcommand its own argv and prgname so "--help" prints
	 * "Usage: porter <command> [OPTION?]". */
	g_autofree char *prgname = g_strdup_printf("porter %s", command);
	g_set_prgname(prgname);
	argv[1] = prgname;
	argc--;
	argv++;

	if (g_str_equal(command, "preview"))
		return cmd_preview(argc, argv);
	if (g_str_equal(command, "lock"))
		return porter_lock_main(argc, argv);
	if (g_str_equal(command, "greet"))
		return porter_greet_main(argc, argv);

	g_printerr("porter: unknown command '%s'\n\n%s", command, usage);
	return EXIT_FAILURE;
}
