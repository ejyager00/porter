// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <gtk/gtk.h>

#include "config.h"
#include "power.h"
#include "sessions.h"

typedef enum {
	PORTER_MODE_GREET,
	PORTER_MODE_LOCK,
} PorterMode;

/* The clock, date and login card. One instance per process; PorterStage moves
 * its widget between monitor windows. */
typedef struct _PorterForm PorterForm;

/* @session is NULL in lock mode when the running session isn't installed. */
typedef void (*PorterSubmitFunc)(PorterForm *form, const char *user, const char *password,
                                 const PorterSession *session, gpointer data);
typedef void (*PorterPowerFunc)(PorterForm *form, PorterPowerAction action, gpointer data);

/* @user and @session_id preselect the entry and dropdown (may be NULL). In
 * lock mode both are shown read-only, and @session_id is displayed as-is if
 * it isn't in @sessions. @sessions must outlive the form. */
PorterForm *porter_form_new(PorterMode mode, const PorterConfig *config, GPtrArray *sessions,
                            const char *user, const char *session_id);
void porter_form_free(PorterForm *form);

void porter_form_set_handlers(PorterForm *form, PorterSubmitFunc submit, PorterPowerFunc power,
                              gpointer data);

GtkWidget *porter_form_get_widget(PorterForm *form);

/* Focus the password entry, or the user entry while it's empty. */
void porter_form_focus(PorterForm *form);

/* While busy, input is insensitive (authentication in flight). */
void porter_form_set_busy(PorterForm *form, gboolean busy);

/* Show @message in the error line, leaving input untouched. */
void porter_form_show_message(PorterForm *form, const char *message);

/* Show @message, clear the password, end busy state and refocus. */
void porter_form_fail(PorterForm *form, const char *message);

/* Handle a key press that arrived at a window not hosting the form: keyboard
 * focus can land on any monitor's surface. Types into the form's current
 * entry (Return submits, BackSpace deletes, Escape clears). Returns TRUE if
 * the key was consumed. */
gboolean porter_form_handle_key(PorterForm *form, guint keyval, GdkModifierType state);

/* Clear the password entry without changing focus or messages. */
void porter_form_clear_password(PorterForm *form);

/* Power buttons are always shown; this greys one out. Lock mode already
 * disables reboot and poweroff regardless. */
void porter_form_set_power_sensitive(PorterForm *form, PorterPowerAction action,
                                     gboolean sensitive);

/* While a power request is in flight, disable all power buttons so a double
 * click can't fire a second logind call. */
void porter_form_set_power_busy(PorterForm *form, gboolean busy);
