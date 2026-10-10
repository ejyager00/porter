# porter — design

A combined greetd greeter and Wayland screen locker that share one UI, so the
login screen and lock screen look identical.

## Requirements (from Eric, 2026-10-10)

- One look for greeter and locker: background image (configurable), clock and
  date, translucent card (the style of the old gtkgreet CSS).
- Card contents: username entry, password entry, session chooser, power
  buttons (sleep / reboot / shut down).
- Lock mode: only the password entry is editable; username and session are
  shown but insensitive; only sleep is enabled among power buttons.
- Sessions: whatever wayland sessions are installed (sway, plasma, ...).
  Wayland only for now; X sessions out of scope.
- Form shown on one configurable monitor (Eric: the Dell, `HDMI-A-3`);
  background on every monitor.
- Greeter remembers last user and session.
- No idle policy (no lock/blank/suspend timeouts).
- Locking must be reliable across suspend/resume (old swaylock-effects setup
  goes white and wedges after wake).
- Loosely coupled to the rest of the system: nothing Guix-specific in the
  program; Guix glue lives in Eric's channel (`~/.guix-channel`).
- Fast build for iterative agent development; prefer a toolkit already in the
  Guix closure.
- License GPL-3.0-or-later; own GitHub repo; packaged in the personal channel.

## Decisions

| Decision | Why |
|---|---|
| C + GTK4 + meson | Clean build in seconds. gtk4-layer-shell 1.3 ships `gtk4-session-lock.h` (ext-session-lock-v1) as a C API. GTK, gtk4-layer-shell, json-glib, linux-pam already in closure. Rejected: Rust (slow cold builds, crate vendoring in Guix), Go/gotk4 (slow cgo build), Qt/QML (no session-lock support), Python (0.5–1 s cold start at before-sleep). |
| One binary, subcommands `greet`, `lock`, `preview` | Identical widgets + CSS is what makes them match. |
| No GtkApplication; plain `gtk_init` + `GMainLoop` | Greeter user has no session bus; avoids D-Bus uniqueness surprises with two lockers. |
| Lock via ext-session-lock-v1 only, never layer-shell fallback | Fail-closed: if porter dies, sway keeps the session locked (paints red). |
| Greeter via greetd JSON IPC (`$GREETD_SOCK`), layer-shell surfaces | greetd does PAM for login; greeter runs unprivileged. |
| Locker does PAM itself in a worker thread | UI never blocks on PAM. |
| Power via logind D-Bus (`Can*`/`Suspend`/`Reboot`/`PowerOff`) | Works with elogind and systemd-logind; `Can*` gates buttons. |
| Lock-before-sleep via swayidle (no timeouts; `before-sleep` + `lock`) with `porter lock --daemonize` forking only after `::locked` | swayidle holds the logind delay inhibitor; porter guarantees "locked" before returning. A second `porter lock` while locked exits 0 (the lock request fails immediately). |
| Background loaded once as a `GdkTexture`, one `GtkPicture` per monitor (`CONTENT_FIT_COVER`) | Cheap multi-monitor. |
| One `PorterForm` widget, kept alive by its own ref and re-parented between monitor windows | Survives monitor hotplug; form moves back to the preferred output when it reappears. |
| Theme forced in code: GTK `Default` theme, dark scheme, font from config | Lock mode runs as the user (user GTK settings apply), greeter as `greeter` (none apply). Forcing them makes both match. |
| Icons bundled in a GResource (Adwaita symbolic, LGPL-3) | Greeter user has no icon theme. |
| `SIGUSR1` unlocks (lock mode) | Same escape hatch swaylock has; only the user/root can send it. |
| Config: GKeyFile INI, `--config` > `$XDG_CONFIG_HOME/porter/porter.ini` > `$XDG_CONFIG_DIRS/porter/porter.ini`; extra CSS file appended after the built-in CSS | Simple, no deps. |

## Source layout

```
src/main.c      subcommand dispatch, preview mode
src/lock.[ch]   porter lock: daemonize, session lock, PAM wiring, SIGUSR1
src/auth.[ch]   PAM check in a GTask worker thread (password copy wiped)
src/power.[ch]  logind Can*/Suspend/Reboot/PowerOff over GDBus
src/theme.[ch]  forced GTK settings + built-in/user CSS
src/log.[ch]    GLib log writer: stderr + log file
src/config.[ch] PorterConfig: INI loading, defaults, unknown-key warnings
src/sessions.[ch] wayland-sessions/*.desktop discovery, current session id
src/form.[ch]   PorterForm: clock/date + card (entries, dropdown, buttons)
src/stage.[ch]  PorterStage: one backdrop window per monitor, form placement
data/porter.css built-in theme (GResource)
data/icons/     bundled symbolic icons (GResource)
scripts/        headless sway harness, lock end-to-end tests
```

Planned: `src/greet.c` + `src/greetd.[ch]` (phase 3).

## Things to remember

- Popups (tooltips, xdg_popup menus) do not display on session-lock surfaces.
  The session dropdown is insensitive in lock mode, so this is fine; don't add
  tooltips that matter in lock mode.
- Link order: gtk4-layer-shell must be linked before libwayland (it is listed
  first in `meson.build` deps).
- Keyboard focus can land on any monitor's surface (confirmed in headless
  sway: focus on HEADLESS-1, form on HEADLESS-2). Each backdrop window has a
  key controller that feeds `porter_form_handle_key()` when it isn't hosting
  the form: printable chars, BackSpace, Escape (clear), Return (submit).
- In lock mode GTK still loads the user's `~/.config/gtk-4.0/gtk.css` (at
  USER priority). Eric has none today; if one appears it could make lock and
  greeter differ. Icon theme is forced to `hicolor` so GTK's built-in widget
  icons are used in both modes (Eric's settings.ini says breeze-dark).
- The gtkgreet card color, rgba(50,50,50,0.5), is nearly invisible over
  library.jpg (measured: 45,60,61 inside vs 28,62,63 outside). A darker
  rgba(10,14,18,0.55) reads clearly. Eric chose to keep the gtkgreet color.
- Sway paints black behind lock surfaces and red when the lock client is
  gone (`sway/lock.c` in 1.12). White is never sway's: it's the client's buffer.
- The greeter runs under its own sway without Eric's kanshi config, so output
  modes/positions/scale must be given to the greeter sway too (phase 5).
- Greeter only sees system-profile fonts.
- Plasma uses its own locker; matching is only guaranteed under sway (or any
  ext-session-lock compositor).
- Recovery if the lock wedges: switch to a TTY, `pkill -USR1 porter` (or
  `WAYLAND_DISPLAY=wayland-1 porter lock` to take over an abandoned lock).
