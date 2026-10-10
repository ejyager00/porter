// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <gio/gio.h>

/* Check @password for @user against PAM service @service in a worker
 * thread. @confdir (normally NULL) reads the service from that directory
 * instead of /etc/pam.d; tests use it. The password is copied and the copy
 * wiped after use. */
void porter_auth_pam_async(const char *service, const char *confdir, const char *user,
                           const char *password, GAsyncReadyCallback callback, gpointer data);

/* On failure the error message is meant for the user ("Incorrect password."). */
gboolean porter_auth_pam_finish(GAsyncResult *result, GError **error);
