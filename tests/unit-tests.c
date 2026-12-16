// SPDX-License-Identifier: GPL-3.0-or-later
#include <glib.h>
#include <glib/gstdio.h>
#include <stdlib.h>

#include "../src/config.h"
#include "../src/sessions.h"

static void
test_session_command_posix(void)
{
	PorterSession s = { .id = "s", .name = "S", .exec = "beta-session --flag \"two words\" \"%f\" %U" };
	g_autoptr(GError) error = NULL;
	g_auto(GStrv) argv = porter_session_command(&s, "/bin/zsh", &error);
	g_assert_no_error(error);
	g_assert_nonnull(argv);
	g_assert_cmpstr(argv[0], ==, "/bin/zsh");
	g_assert_cmpstr(argv[1], ==, "-l");
	g_assert_cmpstr(argv[2], ==, "-c");
	g_assert_cmpstr(argv[3], ==, "exec beta-session --flag 'two words'");
	g_assert_null(argv[4]);
}

static void
test_session_command_escaping_and_empty(void)
{
	PorterSession metachar = { .id = "m", .name = "M", .exec = "run \"$(id)\" \"a%%b\" \"\"" };
	g_autoptr(GError) error = NULL;
	g_auto(GStrv) argv = porter_session_command(&metachar, "/bin/sh", &error);
	g_assert_no_error(error);
	g_assert_nonnull(argv);
	g_assert_cmpstr(argv[3], ==, "exec run '$(id)' a%b ''");

	PorterSession empty = { .id = "e", .name = "E", .exec = "%f %U" };
	g_auto(GStrv) empty_argv = porter_session_command(&empty, "/bin/sh", &error);
	g_assert_null(empty_argv);
	g_assert_nonnull(error);
	g_clear_error(&error);

	PorterSession bad_quote = { .id = "q", .name = "Q", .exec = "sway \"unterminated" };
	g_auto(GStrv) bad_argv = porter_session_command(&bad_quote, "/bin/sh", &error);
	g_assert_null(bad_argv);
	g_assert_nonnull(error);
}

static void
test_session_command_non_posix_shell(void)
{
	PorterSession s = { .id = "s", .name = "S", .exec = "sway" };
	g_autoptr(GError) error = NULL;
	g_auto(GStrv) argv = porter_session_command(&s, "/usr/bin/tcsh", &error);
	g_assert_no_error(error);
	g_assert_nonnull(argv);
	g_assert_cmpstr(argv[0], ==, "/bin/sh");
	g_assert_cmpstr(argv[3], ==, "exec sway");

	g_auto(GStrv) fish_argv = porter_session_command(&s, "/usr/bin/fish", &error);
	g_assert_no_error(error);
	g_assert_cmpstr(fish_argv[0], ==, "/bin/sh");
}

static void
test_session_command_direct(void)
{
	PorterSession s = { .id = "s", .name = "S", .exec = "foo --a=\"%f\" \"%U\" \"\"" };
	g_autoptr(GError) error = NULL;
	g_auto(GStrv) argv = porter_session_command(&s, NULL, &error);
	g_assert_no_error(error);
	g_assert_nonnull(argv);
	g_assert_cmpstr(argv[0], ==, "foo");
	g_assert_cmpstr(argv[1], ==, "--a=");
	g_assert_cmpstr(argv[2], ==, "");
	g_assert_null(argv[3]);
}

static void
test_sessions_desktop_edge_cases(void)
{
	g_autoptr(GError) error = NULL;
	g_autofree char *dir = g_dir_make_tmp("porter-sessions-XXXXXX", &error);
	g_assert_no_error(error);

	g_autofree char *dot_desktop = g_build_filename(dir, ".desktop", NULL);
	g_assert_true(g_file_set_contents(dot_desktop,
	                                  "[Desktop Entry]\nName=EmptyId\nExec=foo\n", -1, &error));

	g_autofree char *edge = g_build_filename(dir, "edge.desktop", NULL);
	g_assert_true(g_file_set_contents(edge,
	                                  "[Desktop Entry]\nName=\nTryExec=\nExec=edge-wm\n", -1, &error));

	const char *dirs[] = { dir, NULL };
	g_autoptr(GPtrArray) sessions = porter_sessions_discover(dirs);
	g_assert_cmpuint(sessions->len, ==, 1);
	const PorterSession *s = g_ptr_array_index(sessions, 0);
	g_assert_cmpstr(s->id, ==, "edge");
	g_assert_cmpstr(s->name, ==, "edge");

	g_unlink(dot_desktop);
	g_unlink(edge);
	g_rmdir(dir);
}

static void
test_sessions_current_id(void)
{
	g_unsetenv("XDG_SESSION_DESKTOP");
	g_setenv("XDG_CURRENT_DESKTOP", ":Sway:wlroots", TRUE);
	g_autofree char *id1 = porter_sessions_current_id();
	g_assert_cmpstr(id1, ==, "sway");

	g_setenv("XDG_CURRENT_DESKTOP", ":::", TRUE);
	g_autofree char *id2 = porter_sessions_current_id();
	g_assert_null(id2);
}

static void
test_config_paths_and_warnings(void)
{
	g_autoptr(GError) error = NULL;
	g_autofree char *dir = g_dir_make_tmp("porter-config-XXXXXX", &error);
	g_assert_no_error(error);
	g_autofree char *path = g_build_filename(dir, "porter.ini", NULL);

	const char *ini =
		"[appearance]\n"
		"background=~/bg.jpg\n"
		"bogus=1\n"
		"[greeter]\n"
		"session-dirs=\n"
		"state-dir=~/porter-state\n"
		"login-shell=maybe\n";
	g_assert_true(g_file_set_contents(path, ini, -1, &error));

	g_autoptr(PorterConfig) cfg = porter_config_load(path, &error);
	g_assert_no_error(error);
	g_assert_nonnull(cfg);
	g_assert_null(cfg->session_dirs);
	g_autofree char *expected_bg = g_build_filename(g_get_home_dir(), "bg.jpg", NULL);
	g_autofree char *expected_state = g_build_filename(g_get_home_dir(), "porter-state", NULL);
	g_assert_cmpstr(cfg->background, ==, expected_bg);
	g_assert_cmpstr(cfg->state_dir, ==, expected_state);
	g_assert_true(cfg->login_shell); /* fallback on invalid boolean */
	g_assert_cmpuint(cfg->warnings->len, ==, 2);

	/* Also test ~/ expansion inside session-dirs. */
	const char *ini2 = "[greeter]\nsession-dirs=~/s1;;/abs/s2\n";
	g_assert_true(g_file_set_contents(path, ini2, -1, &error));
	g_autoptr(PorterConfig) cfg2 = porter_config_load(path, &error);
	g_assert_no_error(error);
	g_assert_nonnull(cfg2->session_dirs);
	g_autofree char *expected_s1 = g_build_filename(g_get_home_dir(), "s1", NULL);
	g_assert_cmpstr(cfg2->session_dirs[0], ==, expected_s1);
	g_assert_cmpstr(cfg2->session_dirs[1], ==, "/abs/s2");
	g_assert_null(cfg2->session_dirs[2]);

	g_unlink(path);
	g_rmdir(dir);
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);
	g_test_add_func("/sessions/command/posix", test_session_command_posix);
	g_test_add_func("/sessions/command/escaping", test_session_command_escaping_and_empty);
	g_test_add_func("/sessions/command/non-posix", test_session_command_non_posix_shell);
	g_test_add_func("/sessions/command/direct", test_session_command_direct);
	g_test_add_func("/sessions/desktop-edge-cases", test_sessions_desktop_edge_cases);
	g_test_add_func("/sessions/current-id", test_sessions_current_id);
	g_test_add_func("/config/paths-and-warnings", test_config_paths_and_warnings);
	return g_test_run();
}
