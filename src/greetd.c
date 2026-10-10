// SPDX-License-Identifier: GPL-3.0-or-later
#include "greetd.h"

#include <gio/gunixsocketaddress.h>
#include <string.h>

/* Messages are a native-endian 32-bit length followed by that many bytes
 * of JSON. */
#define MAX_MESSAGE (1 << 20)

struct _PorterGreetd {
	GSocketConnection *connection;
};

typedef struct {
	char *out;
	gsize out_len;
	guint32 in_len;
	char *in;
} Exchange;

static void
exchange_free(Exchange *exchange)
{
	/* Requests can carry the password. */
	if (exchange->out != NULL)
		explicit_bzero(exchange->out, exchange->out_len);
	g_free(exchange->out);
	g_free(exchange->in);
	g_free(exchange);
}

PorterGreetd *
porter_greetd_connect(const char *path, GError **error)
{
	g_autoptr(GSocketClient) client = g_socket_client_new();
	g_autoptr(GSocketAddress) address = g_unix_socket_address_new(path);
	GSocketConnection *connection =
		g_socket_client_connect(client, G_SOCKET_CONNECTABLE(address), NULL, error);
	if (connection == NULL)
		return NULL;
	PorterGreetd *greetd = g_new0(PorterGreetd, 1);
	greetd->connection = connection;
	return greetd;
}

void
porter_greetd_free(PorterGreetd *greetd)
{
	if (greetd == NULL)
		return;
	g_io_stream_close(G_IO_STREAM(greetd->connection), NULL, NULL);
	g_object_unref(greetd->connection);
	g_free(greetd);
}

/* Read @length bytes into @buffer, then call @callback; takes over @task. */
static void
read_into(GTask *task, void *buffer, gsize length, GAsyncReadyCallback callback)
{
	PorterGreetd *greetd = g_object_get_data(G_OBJECT(task), "porter-greetd");
	GInputStream *input = g_io_stream_get_input_stream(G_IO_STREAM(greetd->connection));
	GCancellable *cancellable = g_task_get_cancellable(task);
	g_input_stream_read_all_async(input, buffer, length, G_PRIORITY_DEFAULT, cancellable,
	                              callback, task);
}

static gboolean
check_read(GObject *source, GAsyncResult *result, gsize expected, GTask *task)
{
	GError *error = NULL;
	gsize n = 0;
	if (!g_input_stream_read_all_finish(G_INPUT_STREAM(source), result, &n, &error)) {
		g_task_return_error(task, error);
		return FALSE;
	}
	if (n != expected) {
		g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_CONNECTION_CLOSED,
		                        "greetd closed the connection");
		return FALSE;
	}
	return TRUE;
}

static void
on_body(GObject *source, GAsyncResult *result, gpointer data)
{
	g_autoptr(GTask) task = data;
	Exchange *exchange = g_task_get_task_data(task);
	if (!check_read(source, result, exchange->in_len, task))
		return;

	g_autoptr(JsonParser) parser = json_parser_new();
	GError *error = NULL;
	if (!json_parser_load_from_data(parser, exchange->in, exchange->in_len, &error)) {
		g_task_return_error(task, error);
		return;
	}
	JsonNode *root = json_parser_get_root(parser);
	if (root == NULL || !JSON_NODE_HOLDS_OBJECT(root)) {
		g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
		                        "greetd sent a response that isn't a JSON object");
		return;
	}
	g_task_return_pointer(task, json_object_ref(json_node_get_object(root)),
	                      (GDestroyNotify)json_object_unref);
}

static void
on_header(GObject *source, GAsyncResult *result, gpointer data)
{
	g_autoptr(GTask) task = data;
	Exchange *exchange = g_task_get_task_data(task);
	if (!check_read(source, result, sizeof exchange->in_len, task))
		return;
	if (exchange->in_len > MAX_MESSAGE) {
		g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
		                        "greetd sent a %u-byte message", exchange->in_len);
		return;
	}
	exchange->in = g_malloc(exchange->in_len);
	read_into(g_steal_pointer(&task), exchange->in, exchange->in_len, on_body);
}

static void
on_written(GObject *source, GAsyncResult *result, gpointer data)
{
	g_autoptr(GTask) task = data;
	Exchange *exchange = g_task_get_task_data(task);
	GError *error = NULL;
	if (!g_output_stream_write_all_finish(G_OUTPUT_STREAM(source), result, NULL, &error)) {
		g_task_return_error(task, error);
		return;
	}
	read_into(g_steal_pointer(&task), &exchange->in_len, sizeof exchange->in_len, on_header);
}

void
porter_greetd_request_async(PorterGreetd *greetd, JsonObject *request,
                            GCancellable *cancellable, GAsyncReadyCallback callback, gpointer data)
{
	GTask *task = g_task_new(NULL, cancellable, callback, data);
	g_task_set_source_tag(task, porter_greetd_request_async);
	/* PorterGreetd isn't a GObject, so it can't be the source object. */
	g_object_set_data(G_OBJECT(task), "porter-greetd", greetd);

	g_autoptr(JsonNode) node = json_node_init_object(json_node_alloc(), request);
	g_autofree char *json = json_to_string(node, FALSE);
	gsize length = strlen(json);

	Exchange *exchange = g_new0(Exchange, 1);
	guint32 header = length;
	exchange->out_len = sizeof header + length;
	exchange->out = g_malloc(exchange->out_len);
	memcpy(exchange->out, &header, sizeof header);
	memcpy(exchange->out + sizeof header, json, length);
	explicit_bzero(json, length);
	g_task_set_task_data(task, exchange, (GDestroyNotify)exchange_free);

	GOutputStream *output = g_io_stream_get_output_stream(G_IO_STREAM(greetd->connection));
	g_output_stream_write_all_async(output, exchange->out, exchange->out_len, G_PRIORITY_DEFAULT,
	                                cancellable, on_written, task);
}

JsonObject *
porter_greetd_request_finish(PorterGreetd *greetd, GAsyncResult *result, GError **error)
{
	g_return_val_if_fail(g_task_is_valid(result, NULL), NULL);
	return g_task_propagate_pointer(G_TASK(result), error);
}
