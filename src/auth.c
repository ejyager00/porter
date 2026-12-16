// SPDX-License-Identifier: GPL-3.0-or-later
#include "auth.h"

#include <security/pam_appl.h>
#include <stdlib.h>
#include <string.h>

#ifndef PAM_MAX_NUM_MSG
#define PAM_MAX_NUM_MSG 32
#endif

#define UNSUPPORTED_PROMPT "This account needs a login prompt porter doesn't support."

typedef struct {
	char *service;
	char *confdir;
	char *user;
	char *password;
	/* Written by the conversation, in the worker thread. */
	gboolean password_sent;      /* the password answers one prompt only */
	gboolean unsupported_prompt; /* PAM asked for more than the password */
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

static void
free_replies(struct pam_response *replies, int n_replies)
{
	for (int i = 0; i < n_replies; i++) {
		if (replies[i].resp != NULL) {
			explicit_bzero(replies[i].resp, strlen(replies[i].resp));
			free(replies[i].resp);
		}
	}
	free(replies);
}

/* PAM's allocator is malloc/free, not g_malloc. */
static int
conversation(int n_messages, const struct pam_message **messages,
             struct pam_response **responses, void *data)
{
	Request *request = data;
	if (n_messages <= 0 || n_messages > PAM_MAX_NUM_MSG || messages == NULL || responses == NULL)
		return PAM_CONV_ERR;
	*responses = NULL;

	struct pam_response *replies = calloc(n_messages, sizeof *replies);
	if (replies == NULL)
		return PAM_BUF_ERR;

	for (int i = 0; i < n_messages; i++) {
		const char *text = messages[i] != NULL && messages[i]->msg != NULL ? messages[i]->msg : "";
		switch (messages[i] != NULL ? messages[i]->msg_style : -1) {
		case PAM_PROMPT_ECHO_OFF:
			/* One password per attempt, like porter greet: a second
			 * secret prompt (OTP, a second factor) must not get the
			 * password again. */
			if (request->password_sent) {
				g_message("pam: unsupported second prompt: %s", text);
				request->unsupported_prompt = TRUE;
				free_replies(replies, n_messages);
				return PAM_CONV_ERR;
			}
			replies[i].resp = strdup(request->password);
			if (replies[i].resp == NULL) {
				free_replies(replies, n_messages);
				return PAM_BUF_ERR;
			}
			request->password_sent = TRUE;
			break;
		case PAM_PROMPT_ECHO_ON:
			/* A visible prompt may echo or log its answer, so it never
			 * gets the password. */
			g_message("pam: unsupported visible prompt: %s", text);
			request->unsupported_prompt = TRUE;
			free_replies(replies, n_messages);
			return PAM_CONV_ERR;
		case PAM_ERROR_MSG:
			g_warning("pam: %s", text);
			break;
		case PAM_TEXT_INFO:
			g_message("pam: %s", text);
			break;
		default:
			g_message("pam: ignoring message of style %d", messages[i] != NULL ? messages[i]->msg_style : -1);
			break;
		}
	}
	*responses = replies;
	return PAM_SUCCESS;
}

static int
start(Request *request, struct pam_conv *conv, pam_handle_t **handle)
{
	if (request->confdir == NULL)
		return pam_start(request->service, request->user, conv, handle);
#ifdef HAVE_PAM_START_CONFDIR
	return pam_start_confdir(request->service, request->user, conv, request->confdir, handle);
#else
	g_warning("--pam-confdir needs pam_start_confdir (Linux-PAM 1.4 or later)");
	return PAM_SYSTEM_ERR;
#endif
}

static void
authenticate(GTask *task, gpointer source, gpointer task_data, GCancellable *cancellable)
{
	Request *request = task_data;
	struct pam_conv conv = { conversation, request };
	pam_handle_t *handle = NULL;

	int rc = start(request, &conv, &handle);
	if (rc != PAM_SUCCESS) {
		g_warning("pam_start(%s): %s", request->service, pam_strerror(handle, rc));
		if (handle != NULL)
			pam_end(handle, rc);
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
		const char *message = request->unsupported_prompt ? UNSUPPORTED_PROMPT
		                      : rc == PAM_AUTH_ERR || rc == PAM_USER_UNKNOWN || rc == PAM_MAXTRIES
		                              ? "Incorrect password."
		                              : reason;
		g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED, "%s", message);
	}
}

void
porter_auth_pam_async(const char *service, const char *confdir, const char *user,
                      const char *password, GCancellable *cancellable,
                      GAsyncReadyCallback callback, gpointer data)
{
	Request *request = g_new0(Request, 1);
	request->service = g_strdup(service);
	request->confdir = g_strdup(confdir);
	request->user = g_strdup(user);
	request->password = g_strdup(password);

	/* PAM can't be interrupted, so the thread runs to the end; with
	 * @cancellable cancelled, the result is G_IO_ERROR_CANCELLED. */
	g_autoptr(GTask) task = g_task_new(NULL, cancellable, callback, data);
	g_task_set_source_tag(task, porter_auth_pam_async);
	g_task_set_task_data(task, request, (GDestroyNotify)request_free);
	g_task_run_in_thread(task, authenticate);
}

gboolean
porter_auth_pam_finish(GAsyncResult *result, GError **error)
{
	return g_task_propagate_boolean(G_TASK(result), error);
}
