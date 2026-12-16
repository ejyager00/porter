// SPDX-License-Identifier: GPL-3.0-or-later
/* A stand-in for greetd's IPC socket, for testing "porter greet" without a
 * real login. Speaks greetd's protocol (native-endian u32 length + JSON),
 * checks passwords against --user NAME:PASSWORD, and logs every request and
 * response to LOG, one JSON object per line, prefixed "> " or "< ".
 *
 *   mock-greetd [--user NAME:PASSWORD]... [--info TEXT] [--start-error] SOCKET LOG
 *
 * Nothing is ever started: start_session is only logged, followed by a
 * "= " line holding the argv that greetd's /bin/sh would exec, each word in
 * [brackets]. greetd joins cmd with spaces and runs it with sh -c, so that's
 * what the greeter's cmd really means. */
#include <errno.h>
#include <json-glib/json-glib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

typedef enum {
	NO_SESSION,
	INFO_SENT,     /* --info: waiting for the info message's (empty) response */
	PROMPT_SENT,   /* waiting for the password */
	AUTHENTICATED,
} State;

static GHashTable *passwords; /* user -> password */
static char *info;
static gboolean start_error;
static FILE *log_file;

static gboolean
read_all(int fd, void *buffer, size_t length)
{
	char *p = buffer;
	while (length > 0) {
		ssize_t n = read(fd, p, length);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			return FALSE;
		p += n;
		length -= n;
	}
	return TRUE;
}

static gboolean
write_all(int fd, const void *buffer, size_t length)
{
	const char *p = buffer;
	while (length > 0) {
		ssize_t n = write(fd, p, length);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			return FALSE;
		p += n;
		length -= n;
	}
	return TRUE;
}

static void
log_object(const char *prefix, JsonObject *object)
{
	g_autoptr(JsonNode) node = json_node_init_object(json_node_alloc(), object);
	g_autofree char *json = json_to_string(node, FALSE);
	fprintf(log_file, "%s%s\n", prefix, json);
	fflush(log_file);
}

/* Log the argv that greetd would exec for start_session's cmd, each word in
 * [brackets]: greetd runs "exec " + cmd joined with spaces under /bin/sh -c,
 * so run the same line with printf in place of exec. */
static void
log_command(JsonObject *request)
{
	JsonArray *cmd = json_object_get_array_member(request, "cmd");
	g_autoptr(GString) line = g_string_new("printf -- '[%s]'");
	for (guint i = 0; cmd != NULL && i < json_array_get_length(cmd); i++)
		g_string_append_printf(line, " %s", json_array_get_string_element(cmd, i));

	char *sh_argv[] = { "/bin/sh", "-c", line->str, NULL };
	g_autofree char *out = NULL;
	g_autoptr(GError) error = NULL;
	if (!g_spawn_sync(NULL, sh_argv, NULL, G_SPAWN_DEFAULT, NULL, NULL,
	                  &out, NULL, NULL, &error))
		fprintf(log_file, "! %s\n", error->message);
	else
		fprintf(log_file, "= %s\n", out);
	fflush(log_file);
}

static gboolean
send_object(int fd, JsonObject *object)
{
	log_object("< ", object);
	g_autoptr(JsonNode) node = json_node_init_object(json_node_alloc(), object);
	g_autofree char *json = json_to_string(node, FALSE);
	guint32 length = strlen(json);
	return write_all(fd, &length, sizeof length) && write_all(fd, json, length);
}

static gboolean
send_success(int fd)
{
	g_autoptr(JsonObject) object = json_object_new();
	json_object_set_string_member(object, "type", "success");
	return send_object(fd, object);
}

static gboolean
send_error(int fd, const char *error_type, const char *description)
{
	g_autoptr(JsonObject) object = json_object_new();
	json_object_set_string_member(object, "type", "error");
	json_object_set_string_member(object, "error_type", error_type);
	json_object_set_string_member(object, "description", description);
	return send_object(fd, object);
}

static gboolean
send_auth_message(int fd, const char *type, const char *text)
{
	g_autoptr(JsonObject) object = json_object_new();
	json_object_set_string_member(object, "type", "auth_message");
	json_object_set_string_member(object, "auth_message_type", type);
	json_object_set_string_member(object, "auth_message", text);
	return send_object(fd, object);
}

static void
serve(int fd)
{
	State state = NO_SESSION;
	g_autofree char *user = NULL;

	for (;;) {
		guint32 length;
		if (!read_all(fd, &length, sizeof length) || length == 0 || length > (1 << 20))
			return;
		g_autofree char *json = g_malloc(length);
		if (!read_all(fd, json, length))
			return;

		g_autoptr(JsonParser) parser = json_parser_new();
		if (!json_parser_load_from_data(parser, json, length, NULL) ||
		    !JSON_NODE_HOLDS_OBJECT(json_parser_get_root(parser))) {
			fprintf(log_file, "! malformed request\n");
			return;
		}
		JsonObject *request = json_node_get_object(json_parser_get_root(parser));
		log_object("> ", request);
		const char *type = json_object_get_string_member_with_default(request, "type", "");

		gboolean ok;
		if (g_str_equal(type, "create_session")) {
			if (state != NO_SESSION) {
				ok = send_error(fd, "error", "a session is already being configured");
			} else {
				g_free(user);
				user = g_strdup(json_object_get_string_member_with_default(request, "username", ""));
				state = info != NULL ? INFO_SENT : PROMPT_SENT;
				ok = info != NULL ? send_auth_message(fd, "info", info)
				                  : send_auth_message(fd, "secret", "Password: ");
			}
		} else if (g_str_equal(type, "post_auth_message_response")) {
			if (state == INFO_SENT) {
				state = PROMPT_SENT;
				ok = send_auth_message(fd, "secret", "Password: ");
			} else if (state == PROMPT_SENT) {
				const char *response =
					json_object_get_string_member_with_default(request, "response", NULL);
				const char *expected = g_hash_table_lookup(passwords, user);
				if (expected != NULL && g_strcmp0(response, expected) == 0) {
					state = AUTHENTICATED;
					ok = send_success(fd);
				} else {
					/* Like greetd: the greeter must cancel_session. */
					ok = send_error(fd, "auth_error", "pam_authenticate: AUTH_ERR");
				}
			} else {
				ok = send_error(fd, "error", "no authentication in progress");
			}
		} else if (g_str_equal(type, "start_session")) {
			log_command(request);
			if (state != AUTHENTICATED)
				ok = send_error(fd, "error", "session not authenticated");
			else if (start_error)
				ok = send_error(fd, "error", "mock start failure");
			else
				ok = send_success(fd);
		} else if (g_str_equal(type, "cancel_session")) {
			state = NO_SESSION;
			ok = send_success(fd);
		} else {
			ok = send_error(fd, "error", "unknown request");
		}
		if (!ok)
			return;
	}
}

int
main(int argc, char **argv)
{
	g_auto(GStrv) users = NULL;
	const GOptionEntry entries[] = {
		{ "user", 0, 0, G_OPTION_ARG_STRING_ARRAY, &users, "Accept PASSWORD for NAME", "NAME:PASSWORD" },
		{ "info", 0, 0, G_OPTION_ARG_STRING, &info, "Send this info message before the prompt", "TEXT" },
		{ "start-error", 0, 0, G_OPTION_ARG_NONE, &start_error, "Refuse start_session", NULL },
		{ NULL },
	};
	g_autoptr(GOptionContext) context = g_option_context_new("SOCKET LOG - fake greetd");
	g_option_context_add_main_entries(context, entries, NULL);
	g_autoptr(GError) error = NULL;
	if (!g_option_context_parse(context, &argc, &argv, &error) || argc != 3) {
		g_printerr("mock-greetd: %s\n", error != NULL ? error->message : "need SOCKET and LOG");
		return EXIT_FAILURE;
	}

	passwords = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
	for (char **u = users; u != NULL && *u != NULL; u++) {
		g_auto(GStrv) parts = g_strsplit(*u, ":", 2);
		if (parts[0] == NULL || parts[1] == NULL) {
			g_printerr("mock-greetd: --user wants NAME:PASSWORD\n");
			return EXIT_FAILURE;
		}
		g_hash_table_insert(passwords, g_strdup(parts[0]), g_strdup(parts[1]));
	}

	log_file = fopen(argv[2], "a");
	if (log_file == NULL) {
		g_printerr("mock-greetd: %s: %s\n", argv[2], g_strerror(errno));
		return EXIT_FAILURE;
	}

	struct sockaddr_un address = { .sun_family = AF_UNIX };
	if (strlen(argv[1]) >= sizeof address.sun_path) {
		g_printerr("mock-greetd: socket path too long\n");
		return EXIT_FAILURE;
	}
	strcpy(address.sun_path, argv[1]);
	unlink(argv[1]);
	int listener = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (listener < 0 || bind(listener, (struct sockaddr *)&address, sizeof address) != 0 ||
	    listen(listener, 4) != 0) {
		g_printerr("mock-greetd: %s: %s\n", argv[1], g_strerror(errno));
		return EXIT_FAILURE;
	}
	fprintf(log_file, "listening\n");
	fflush(log_file);

	for (;;) {
		int fd = accept(listener, NULL, NULL);
		if (fd < 0) {
			if (errno == EINTR)
				continue;
			g_printerr("mock-greetd: accept: %s\n", g_strerror(errno));
			return EXIT_FAILURE;
		}
		fprintf(log_file, "connected\n");
		fflush(log_file);
		serve(fd);
		close(fd);
		fprintf(log_file, "disconnected\n");
		fflush(log_file);
	}
}
