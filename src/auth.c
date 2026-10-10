// SPDX-License-Identifier: GPL-3.0-or-later
#include "auth.h"

#include <security/pam_appl.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
	char *service;
	char *confdir;
	char *user;
	char *password;
} Request;

static void
request_free(Request *request)
{
	if (request->password != NULL)
		explicit_bzero(request->password, strlen(request->password));
	g_free(request->password);
	g_free(request->service);
	g_free(request->confdir);
	g_free(request->user);
	g_free(request);
}

/* PAM's allocator is malloc/free, not g_malloc. */
static int
conversation(int n_messages, const struct pam_message **messages,
             struct pam_response **responses, void *data)
{
	Request *request = data;
	struct pam_response *replies = calloc(n_messages, sizeof *replies);
	if (replies == NULL)
		return PAM_BUF_ERR;

	for (int i = 0; i < n_messages; i++) {
		switch (messages[i]->msg_style) {
		case PAM_PROMPT_ECHO_OFF:
		case PAM_PROMPT_ECHO_ON:
			replies[i].resp = strdup(request->password);
			if (replies[i].resp == NULL)
				goto fail;
			break;
		case PAM_ERROR_MSG:
			g_warning("pam: %s", messages[i]->msg);
			break;
		case PAM_TEXT_INFO:
			g_message("pam: %s", messages[i]->msg);
			break;
		}
	}
	*responses = replies;
	return PAM_SUCCESS;

fail:
	for (int i = 0; i < n_messages; i++) {
		if (replies[i].resp != NULL) {
			explicit_bzero(replies[i].resp, strlen(replies[i].resp));
			free(replies[i].resp);
		}
	}
	free(replies);
	return PAM_BUF_ERR;
}

static void
authenticate(GTask *task, gpointer source, gpointer task_data, GCancellable *cancellable)
{
	Request *request = task_data;
	struct pam_conv conv = { conversation, request };
	pam_handle_t *handle = NULL;

	int rc = request->confdir != NULL
	         ? pam_start_confdir(request->service, request->user, &conv, request->confdir, &handle)
	         : pam_start(request->service, request->user, &conv, &handle);
	if (rc != PAM_SUCCESS) {
		g_warning("pam_start(%s): %s", request->service, pam_strerror(handle, rc));
		g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_FAILED,
		                        "Authentication is unavailable.");
		return;
	}

	rc = pam_authenticate(handle, 0);
	if (rc == PAM_SUCCESS) {
		/* Like swaylock: refresh credentials such as Kerberos tickets. */
		pam_setcred(handle, PAM_REFRESH_CRED);
	}

	g_autofree char *reason = g_strdup(pam_strerror(handle, rc));
	pam_end(handle, rc);

	if (rc == PAM_SUCCESS) {
		g_message("authentication succeeded for %s", request->user);
		g_task_return_boolean(task, TRUE);
	} else {
		g_message("authentication failed for %s: %s", request->user, reason);
		const char *message = rc == PAM_AUTH_ERR || rc == PAM_USER_UNKNOWN || rc == PAM_MAXTRIES
		                      ? "Incorrect password."
		                      : reason;
		g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED, "%s", message);
	}
}

void
porter_auth_pam_async(const char *service, const char *confdir, const char *user,
                      const char *password, GAsyncReadyCallback callback, gpointer data)
{
	Request *request = g_new0(Request, 1);
	request->service = g_strdup(service);
	request->confdir = g_strdup(confdir);
	request->user = g_strdup(user);
	request->password = g_strdup(password);

	g_autoptr(GTask) task = g_task_new(NULL, NULL, callback, data);
	g_task_set_source_tag(task, porter_auth_pam_async);
	g_task_set_task_data(task, request, (GDestroyNotify)request_free);
	g_task_run_in_thread(task, authenticate);
}

gboolean
porter_auth_pam_finish(GAsyncResult *result, GError **error)
{
	return g_task_propagate_boolean(G_TASK(result), error);
}
