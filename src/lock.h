// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/* "porter lock": lock the session with ext-session-lock-v1 and check the
 * password with PAM. Returns the process exit status. */
int porter_lock_main(int argc, char **argv);
