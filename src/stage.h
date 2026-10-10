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
