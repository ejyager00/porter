// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <gio/gio.h>

typedef enum {
	PORTER_POWER_SUSPEND,
	PORTER_POWER_REBOOT,
	PORTER_POWER_POWEROFF,
	PORTER_POWER_N_ACTIONS,
} PorterPowerAction;

/* Human label ("Sleep") and bundled icon name for @action. */
const char *porter_power_label(PorterPowerAction action);
const char *porter_power_icon(PorterPowerAction action);
/* User-facing error line when @action fails ("Couldn't sleep."). */
const char *porter_power_failed_message(PorterPowerAction action);

typedef void (*PorterPowerAvailableFunc)(PorterPowerAction action, gboolean available,
                                         gpointer data);
typedef void (*PorterPowerDoneFunc)(PorterPowerAction action, const GError *error,
                                    gpointer data);

/* Ask logind (CanSuspend etc.) which actions this session may perform
 * without interactive authorization; @func runs once per action. Nothing
 * runs after @cancellable is cancelled. */
void porter_power_query(GCancellable *cancellable, PorterPowerAvailableFunc func, gpointer data);

/* Ask logind to perform @action. @done gets NULL on success. */
void porter_power_request(PorterPowerAction action, GCancellable *cancellable,
                          PorterPowerDoneFunc done, gpointer data);
