// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/* "porter greet": the greetd greeter. Talks to greetd over $GREETD_SOCK and
 * shows one layer-shell surface per monitor. Returns the process exit
 * status. */
int porter_greet_main(int argc, char **argv);
