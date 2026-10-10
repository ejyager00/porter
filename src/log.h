// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/* Send GLib log messages to @path (appended; rotated to @path.old past
 * 1 MiB) as well as stderr. Debug messages reach the file only when
 * G_MESSAGES_DEBUG enables them. @path NULL: stderr only. */
void porter_log_init(const char *path);
