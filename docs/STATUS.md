# porter — status

Read this first when resuming. Update it at the end of every work session.

## Phases

- [x] 0. Scaffold: repo, meson, manifest.scm, docs.
- [x] 1. UI + `porter preview`: card, clock/date, session dropdown, power row,
      per-monitor backdrop, config + CSS. Eric iterates on the look here.
- [x] 2. `porter lock`: gtk4-session-lock, PAM in a worker thread, monitor
      hotplug, key forwarding between monitor surfaces, `--daemonize` after
      `::locked`, exit 0 if already locked, SIGUSR1 unlock, log file.
      Test in headless sway: kill -9 (expect red, recover by relocking),
      `swaymsg create_output` / `output X unplug` while locked.
- [x] 3. `porter greet`: greetd IPC, session discovery, launch via login shell,
      remember last user/session (state dir), mock greetd for tests.
- [x] 4. Power: logind D-Bus, `Can*` gating (code done in phase 2).
      Verified on the real greeter 2026-10-10: Sleep, Restart and Shut down
      all work.
- [x] 5. Guix integration: greeter, locker and power all running from the
      channel package; cmd-quoting login bug fixed in 5e54629. See "Phase 5
      layout" below.
- [x] 6. Soak: in daily use on Eric's desktop (confirmed 2026-12-16); no
      open issues.

## Current state

**All phases done; nothing outstanding** (as of 2026-12-16). Eric has run
porter as greeter and locker on the real desktop for a while without
problems. Last code change: 5e54629 (pushed to github.com/ejyager00/porter
`master`).

**Past bug (fixed in 5e54629):** greetd joins start_session's `cmd` with
spaces and runs it with `/bin/sh -c`, so `["zsh","-l","-c","exec sway"]`
became `exec zsh -l -c exec sway`: zsh runs a bare `exec`, exits, and greetd
shows the greeter again. Fix: `src/greet.c` `g_shell_quote`s each cmd word;
mock-greetd logs the argv greetd's sh would exec (`= [w1][w2]…`) and
greet-tests check it via `runs`.

- `porter preview`: UI with fake auth (phase 1).
- `porter lock [-f] [--pam-service S] [--log-file F] [--config F]`:
  - Locks with gtk4-session-lock and checks the password with PAM in a
    GTask thread.
  - `-f` forks before `gtk_init` and returns once sway confirms the lock
    (exit 0 with "already locked" if another lock holds it). The child's
    stdio goes to /dev/null, so `$(porter lock -f)` doesn't hang.
  - `SIGUSR1` unlocks.
  - Calls `gdk_display_sync` before exit so the unlock reaches sway
    (otherwise the screen turns red).
  - Uses the cairo renderer unless `GSK_RENDERER` is set.
  - Logs to `$XDG_STATE_HOME/porter/lock.log`.
- `porter greet [--config F] [--log-file F]`:
  - Connects to `$GREETD_SOCK` (exit 1 if unset), one layer-shell overlay
    surface per monitor, keyboard EXCLUSIVE only on the form's surface.
  - create_session → password for the first prompt → start_session with
    `SHELL -l -c 'exec EXEC'` and XDG_* env → save state → exit 0.
    Errors: cancel_session, then show the message (auth_error = "Incorrect
    password." or the last PAM message).
  - Remembers user/session in `STATE-DIR/state.ini`; logs to
    `STATE-DIR/greet.log`. Cairo renderer like lock mode.
- Tests (`scripts/test-lib.sh` shared; `PORTER=/path/to/porter` tests
  another binary, e.g. the Guix package):
  - `meson test -C build`: GLib unit tests (`tests/unit-tests.c`) covering
    `sessions.c` command parsing/quoting/non-POSIX fallback and `config.c`
    path expansion/warnings.
  - `scripts/lock-tests.sh`: 6 tests (unlock, wrong password, daemonize with
    closed stdio, kill -9 recovery, hotplug, form-output appearing late).
  - `scripts/greet-tests.sh`: 9 tests against `build/mock-greetd` (login,
    wrong password then right, remembered user/session, default-session
    with login-shell=false, PAM info message, start_session error, unplug
    with keyboard following the form, output added, no GREETD_SOCK).
  - All pass.
- The error line reserves its space; the clock top stays at the same y.
- Lock takes about 75 ms from start to `locked` in headless sway.

## Phase 5 layout

- `~/.guix-channel/guix/ejyager00/packages/porter.scm` (channel 91a2a9b): `porter`, meson,
  git-fetch of github.com/ejyager00/porter at 3d6fd64. The GitHub repo
  doesn't exist yet; the build used a checkout added to the store under
  the same hash (`guix repl` + `add-to-store "porter-0.1.0-0.3d6fd64-checkout"
  #t "sha256" DIR`), so it is exactly what git-fetch will produce.
- `~/.dots/dotfiles/porter/porter.ini.in` + `(dotfiles porter)`: one
  config for both modes (`%porter-config`): background = library.jpg in
  the store, form-output=HDMI-A-3, default-user=eric,
  session-dirs=/run/current-system/profile/share/wayland-sessions,
  state-dir=/var/lib/porter. Replaces the planned /etc/porter/porter.ini.
- `~/.dots/roundabits/services/porter.scm`:
  - `porter-greetd-session CONFIG #:sway-configuration TEXT`: greetd
    default-session program; sets HOME=/var/lib/porter,
    XDG_RUNTIME_DIR=/run/porter, logs sway to /var/lib/porter/sway.log
    (truncated per run), runs sway with `xwayland disable` and
    `exec "porter greet --config CONFIG; swaymsg exit"`.
  - `porter-service-type`: `unix-pam-service "porter"` + activation that
    creates /var/lib/porter (0755) and /run/porter (0700) owned by greeter.
- sys-config: gtkgreet CSS and swaylock-effects screen-locker removed;
  greetd uses porter-greetd-session with the kanshi output layout (EDID
  names; Dell 0,0, Acer 1920,0).
- home-config: `porter/porter.ini` = `%porter-config`; swaylock config and
  package removed, `porter` package added; guix-autostart runs
  `swayidle -w before-sleep 'porter lock -f'` (swayidle links elogind);
  powermenu: `lock) run porter lock`, `sleep) run porter lock -f && run
  loginctl suspend`.
- Built: `guix system build -L ~/.guix-channel/guix sys-config.scm` and
  `guix home build -L ~/.guix-channel/guix home-config.scm` both succeed.

## Next steps

None outstanding. Optional idea: `source-profile? #f` on the greetd terminal
(the login shell already sources both profiles).

## Eric's answers / decisions log

- 2026-10-10: name `porter` OK (getporter.org's CNAB CLI shares the name; not
  in Guix, different domain; accepted). Form on Dell `HDMI-A-3`, configurable;
  background on both. Card style from old gtkgreet CSS; `library.jpg` default
  background. Clock + date. Remember last user/session. Wayland only. No idle
  policy. GPL-3.0-or-later, own GitHub repo, package in personal channel.
- 2026-10-10: keep gtkgreet's card color rgba(50,50,50,0.5) (the built-in
  default). Reserve space for the error line. Go ahead with phase 2.
- 2026-10-10: phase 2 committed by Eric (a36aa9e). Go ahead with phase 3.
  Agent's calls (not asked): login-shell wrapper on by default
  (configurable), one password per login attempt, restart/shut down act
  immediately without a confirm step.
- 2026-10-10: phase 3 committed by Eric (3d6fd64). Go ahead with phase 5.
  Agent's calls: one store config shared by greeter (`--config`) and
  locker (`~/.config/porter/porter.ini`) instead of /etc/porter;
  /var/lib/porter as the greeter's HOME and /run/porter as its runtime
  dir instead of Guix's /tmp/.greeter-home; powermenu suspends only if
  `porter lock -f` succeeds.

## Findings

- Old setup: greetd + gtkgreet (in a greeter sway) and swaylock-effects
  1.7.0.0 via `screen-locker-service-type` (`~/.dots/sys-config.scm`).
  Eric's global CLAUDE.md says SDDM; that is stale.
- swayidle is not installed; nothing locks before sleep except
  `powermenu.sh` (`swaylock -f; sleep 5; loginctl suspend`).
- Post-wake symptom: black flash, then white screen, no input, TTY works.
  Sway never paints white, so swaylock-effects was alive but wedged (likely
  amdgpu re-enumerating DP outputs on resume and the fork's surface handling).
  Workaround until porter lands: from a TTY, `pkill -USR1 swaylock`.
- Only `sway.desktop` exists in `/run/current-system/profile/share/wayland-sessions`.
- `/var/log/messages` is root-only; ask Eric before using sudo.
- 2026-10-10 (phase 2): on hotplug, GDK announces a monitor before its
  connector name is known (`gdk_monitor_get_connector` is NULL in the
  session-lock `::monitor` handler). The stage re-places the form on
  `notify::connector`. Without this, the Dell coming back after resume
  wouldn't get the form.
- Sway paints a locked output black until its lock surface draws its first
  frame, so "locked" and "unlocked" look the same for a moment.
- Headless sway talks to the real system logind: tests must never press
  power buttons.
- 2026-10-10 (phase 3): Guix's greetd is 0.10.3 with `source_profile` on;
  gtkgreet used to run plain `sway`. Eric's zsh login profile
  (`~/.config/zsh/.zprofile`) sources `/etc/profile` and `~/.profile`, so
  the login-shell wrapper reads them a second time; harmless.
- Sway moves outputs left when one is unplugged (HEADLESS-3 goes from
  x=3840 to x=1920), so pixel probes must follow the new position.
- 2026-10-10 (phase 5): config paths must not use `~/` for the greeter:
  its HOME is /var/lib/porter. In an empty environment the packaged binary
  renders the JPEG background, icons and fonts fine; GTK warns "Unable to
  acquire session bus" (no session bus for the greeter; harmless).
- 2026-10-10 (first real boot): greetd 0.10's `cmd` is not an argv. It is
  joined with spaces into `exec …` for `/bin/sh -c` (session/worker.rs,
  with or without source_profile), so each element is a shell word that
  needs quoting. The mock had treated it as an argv, so tests passed.
  A failed session start is silent in greet.log: porter exits after
  start_session succeeds, and the session's stderr goes to greetd's log
  (/var/log/messages, root-only).
