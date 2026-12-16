// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <gtk/gtk.h>

#include "config.h"
#include "form.h"

/* One backdrop window per monitor; the form lives on the configured
 * monitor's window (appearance.form-output), else the first monitor that has
 * a window, and moves when windows come and go. */
typedef struct _PorterStage PorterStage;

PorterStage *porter_stage_new(const PorterConfig *config, PorterForm *form);
void porter_stage_free(PorterStage *stage);

/* Create an unrealized backdrop window for @monitor and track it until it's
 * destroyed. The caller decides how it's shown (session lock, layer shell,
 * fullscreen, plain window). */
GtkWindow *porter_stage_add_monitor(PorterStage *stage, GdkMonitor *monitor);

/* Called whenever the form moves: once for the window it left (FALSE) and
 * once for the window now hosting it (TRUE). A window that is being
 * destroyed gets no call. The new host may not be set up yet (e.g. inside
 * porter_stage_add_monitor()). */
typedef void (*PorterStageHostFunc)(GtkWindow *window, gboolean hosts_form, gpointer data);
void porter_stage_set_host_func(PorterStage *stage, PorterStageHostFunc func, gpointer data);

/* The window hosting the form, or NULL. */
GtkWindow *porter_stage_get_form_window(PorterStage *stage);

/* Connector name for logging, or "(unknown)" before GDK learns it. */
const char *porter_monitor_name(GdkMonitor *monitor);
