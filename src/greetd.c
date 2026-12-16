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
	/* Each exchange holds the connection, so freeing the PorterGreetd
	 * mid-request can't pull it out from under the callbacks. */
	GSocketConnection *connection;
	char *out; /* the whole frame: header + JSON */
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
	g_clear_object(&exchange->connection);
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
	Exchange *exchange = g_task_get_task_data(task);
	GInputStream *input = g_io_stream_get_input_stream(G_IO_STREAM(exchange->connection));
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
	/* An empty body can't be JSON (and g_malloc(0) is NULL). */
	if (exchange->in_len == 0 || exchange->in_len > MAX_MESSAGE) {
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

/* Allocate a frame for a @length-byte body and write its header; returns
 * where the body goes. */
static char *
frame_new(Exchange *exchange, gsize length)
{
	guint32 header = length;
	exchange->out_len = sizeof header + length;
	exchange->out = g_malloc(exchange->out_len);
	memcpy(exchange->out, &header, sizeof header);
	return exchange->out + sizeof header;
}

static GTask *
task_new(PorterGreetd *greetd, GCancellable *cancellable, GAsyncReadyCallback callback,
         gpointer data, Exchange **exchange)
{
	GTask *task = g_task_new(NULL, cancellable, callback, data);
	g_task_set_source_tag(task, porter_greetd_request_async);
	*exchange = g_new0(Exchange, 1);
	(*exchange)->connection = g_object_ref(greetd->connection);
	g_task_set_task_data(task, *exchange, (GDestroyNotify)exchange_free);
	return task;
}

/* Send the exchange's frame, then read the response; takes over @task. */
static void
send_frame(GTask *task)
{
	Exchange *exchange = g_task_get_task_data(task);
	GOutputStream *output = g_io_stream_get_output_stream(G_IO_STREAM(exchange->connection));
	g_output_stream_write_all_async(output, exchange->out, exchange->out_len, G_PRIORITY_DEFAULT,
	                                g_task_get_cancellable(task), on_written, task);
}

void
porter_greetd_request_async(PorterGreetd *greetd, JsonObject *request,
                            GCancellable *cancellable, GAsyncReadyCallback callback, gpointer data)
{
	Exchange *exchange;
	GTask *task = task_new(greetd, cancellable, callback, data, &exchange);

	g_autoptr(JsonNode) node = json_node_init_object(json_node_alloc(), request);
	g_autofree char *json = json_to_string(node, FALSE);
	gsize length = strlen(json);
	if (length > MAX_MESSAGE) {
		g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_MESSAGE_TOO_LARGE,
		                        "request too large for greetd (%" G_GSIZE_FORMAT " bytes)", length);
		g_object_unref(task);
		return;
	}
	memcpy(frame_new(exchange, length), json, length);
	send_frame(task);
}

/* JSON string escaping, measured first so the body can be written straight
 * into the frame: no reallocated (and so unwiped) copies of the password. */
static gsize
escaped_length(const char *text)
{
	gsize n = 0;
	for (const guchar *p = (const guchar *)text; *p != '\0'; p++)
		n += *p == '"' || *p == '\\' ? 2 : *p < 0x20 ? 6 : 1;
	return n;
}

static char *
write_escaped(char *out, const char *text)
{
	static const char hex[] = "0123456789abcdef";
	for (const guchar *p = (const guchar *)text; *p != '\0'; p++) {
		if (*p == '"' || *p == '\\') {
			*out++ = '\\';
			*out++ = *p;
		} else if (*p < 0x20) {
			memcpy(out, "\\u00", 4);
			out[4] = hex[*p >> 4];
			out[5] = hex[*p & 0xf];
			out += 6;
		} else {
			*out++ = *p;
		}
	}
	return out;
}

#define RESPONSE_HEAD "{\"type\":\"post_auth_message_response\""
#define RESPONSE_MEMBER ",\"response\":\""
#define RESPONSE_TAIL "\"}"

void
porter_greetd_respond_async(PorterGreetd *greetd, const char *response,
                            GCancellable *cancellable, GAsyncReadyCallback callback, gpointer data)
{
	Exchange *exchange;
	GTask *task = task_new(greetd, cancellable, callback, data, &exchange);

	if (response == NULL) {
		memcpy(frame_new(exchange, strlen(RESPONSE_HEAD "}")), RESPONSE_HEAD "}",
		       strlen(RESPONSE_HEAD "}"));
		send_frame(task);
		return;
	}

	gsize length = strlen(RESPONSE_HEAD RESPONSE_MEMBER) + escaped_length(response) +
	               strlen(RESPONSE_TAIL);
	if (length > MAX_MESSAGE) {
		g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_MESSAGE_TOO_LARGE,
		                        "response too large for greetd");
		g_object_unref(task);
		return;
	}
	char *p = frame_new(exchange, length);
	memcpy(p, RESPONSE_HEAD RESPONSE_MEMBER, strlen(RESPONSE_HEAD RESPONSE_MEMBER));
	p = write_escaped(p + strlen(RESPONSE_HEAD RESPONSE_MEMBER), response);
	memcpy(p, RESPONSE_TAIL, strlen(RESPONSE_TAIL));
	send_frame(task);
}

JsonObject *
porter_greetd_request_finish(PorterGreetd *greetd, GAsyncResult *result, GError **error)
{
	g_return_val_if_fail(g_task_is_valid(result, NULL), NULL);
	return g_task_propagate_pointer(G_TASK(result), error);
}
