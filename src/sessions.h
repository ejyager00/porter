// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <glib.h>

typedef struct {
	char *id;            /* desktop file basename without ".desktop" */
	char *name;          /* Name= */
	char *exec;          /* Exec= */
	char *desktop_names; /* DesktopNames= joined with ':', or NULL */
} PorterSession;

/* Scan @dirs (NULL = each $XDG_DATA_DIRS entry + "/wayland-sessions") for
 * session desktop files. Earlier directories win on duplicate ids. Returns
 * an array of PorterSession sorted by name. */
GPtrArray *porter_sessions_discover(const char *const *dirs);

/* Find by id, or NULL. */
const PorterSession *porter_sessions_find(GPtrArray *sessions, const char *id);

/* The running session's id from $XDG_SESSION_DESKTOP, else the first entry
 * of $XDG_CURRENT_DESKTOP, lowercased; NULL if neither is set. */
char *porter_sessions_current_id(void);

/* The argv that starts @session: Exec= without field codes, wrapped as
 * "@shell -l -c 'exec ...'" when @shell is non-NULL so the user's login
 * profile is read, else split into words. */
char **porter_session_command(const PorterSession *session, const char *shell, GError **error);
