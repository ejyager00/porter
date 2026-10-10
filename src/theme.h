// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "config.h"

/* Force theme, font, icons and load CSS so the look doesn't depend on whose
 * GTK settings are in effect: lock mode runs as the user, greet mode as the
 * greeter user. Call after gtk_init(). */
void porter_theme_load(const PorterConfig *config);
