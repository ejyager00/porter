# porter

A greetd greeter and Wayland screen locker that share one UI, so the login
screen and the lock screen look the same: background image, clock and date,
and a card with username, password, session chooser, and sleep / restart /
shut down buttons. On the lock screen only the password is editable and only
sleep is available.

- `porter greet`: greetd greeter (greetd JSON IPC; runs under a small
  compositor such as sway or cage). *Not implemented yet.*
- `porter lock [-f]`: screen locker using ext-session-lock-v1, so a crash
  leaves the session locked. Checks the password with PAM (service
  `lock.pam-service`, default `porter`). `-f` returns once the screen is
  locked, and returns 0 at once if it's already locked, which suits
  `swayidle -w before-sleep 'porter lock -f'`. `SIGUSR1` unlocks. Logs to
  `$XDG_STATE_HOME/porter/lock.log`.
- `porter preview`: the UI with fake authentication, for development. The
  password `wrong` fails; anything else succeeds.

Written in C with GTK 4 and gtk4-layer-shell. See `docs/DESIGN.md`.

## Build

    meson setup build
    meson compile -C build

Dependencies: GTK ≥ 4.12, gtk4-layer-shell ≥ 1.2, GLib. On Guix,
`guix shell -m manifest.scm` provides everything.

## Configure

See `data/porter.ini.example`.

## License

GPL-3.0-or-later. Bundled icons are from adwaita-icon-theme (LGPL-3.0 /
CC-BY-SA-3.0); see `data/icons/README`.
