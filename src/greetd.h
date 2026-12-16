// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <gio/gio.h>
#include <json-glib/json-glib.h>

/* A connection to greetd's IPC socket. Each request gets exactly one
 * response; requests must not overlap. */
typedef struct _PorterGreetd PorterGreetd;

PorterGreetd *porter_greetd_connect(const char *path, GError **error);
void porter_greetd_free(PorterGreetd *greetd);

/* Send @request (a JSON object; the caller keeps its ref) and read the
 * response. */
void porter_greetd_request_async(PorterGreetd *greetd, JsonObject *request,
                                 GCancellable *cancellable, GAsyncReadyCallback callback,
                                 gpointer data);
/* Send post_auth_message_response with @response (NULL: none). Built
 * directly into a buffer that is wiped afterwards, since @response is
 * usually the password; finish with porter_greetd_request_finish(). */
void porter_greetd_respond_async(PorterGreetd *greetd, const char *response,
                                 GCancellable *cancellable, GAsyncReadyCallback callback,
                                 gpointer data);
/* The response object, or NULL with @error on I/O or framing errors. */
JsonObject *porter_greetd_request_finish(PorterGreetd *greetd, GAsyncResult *result,
                                         GError **error);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(PorterGreetd, porter_greetd_free)
