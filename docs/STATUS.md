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
- [ ] 3. `porter greet`: greetd IPC, session discovery, launch via login shell,
      remember last user/session (state dir), mock greetd for tests.
- [ ] 4. Power: logind D-Bus, `Can*` gating (code done in phase 2). Verify
      the greeter session is active+local so polkit permits reboot/poweroff.
- [ ] 5. Guix integration (stop before any reconfigure; Eric approves):
      package in `~/.guix-channel`, greetd session record with Eric's output
      config, PAM service, swayidle in home-config (no timeouts), update
      `~/.dots/dotfiles/powermenu.sh` (drop `sleep 5`), remove gtkgreet and
      swaylock-effects.
- [ ] 6. Soak: real suspend/resume cycles on both monitors.

## Current state

Phases 1 and 2 done (2026-10-10). Phase 4's logind code also landed early,
because the lock screen's Sleep button needs it.

- `porter preview`: UI with fake auth (phase 1).
- `porter lock [-f] [--pam-service S] [--log-file F] [--config F]`:
  - Locks with gtk4-session-lock and checks the password with PAM in a
    GTask thread.
  - `-f` forks before `gtk_init` and returns once sway confirms the lock
    (exit 0 with "already locked" if another lock holds it).
  - `SIGUSR1` unlocks.
  - Calls `gdk_display_sync` before exit so the unlock reaches sway
    (otherwise the screen turns red).
  - Uses the cairo renderer unless `GSK_RENDERER` is set.
  - Logs to `$XDG_STATE_HOME/porter/lock.log`.
- `scripts/lock-tests.sh`: 6 end-to-end tests (unlock, wrong password,
  daemonize, kill -9 recovery, hotplug, form-output appearing late). All pass,
  3 runs in a row.
- The error line reserves its space; the clock top stays at the same y.
- Lock takes about 75 ms from start to `locked` in headless sway.
- Commits: none yet. Eric's git signs with GPG and pinentry timed out
  unattended; everything is staged/uncommitted. Commit when Eric can unlock
  GPG (don't bypass signing).

## Next steps

1. Eric may try `build/porter lock --pam-service swaylock` on his live
   session (recovery: TTY, `pkill -USR1 porter`).
2. Phase 3: `porter greet` (greetd IPC with json-glib, layer-shell windows
   per monitor, session launch via login shell, state dir for last
   user/session, a mock greetd for tests).
3. Phase 4 leftovers: verify greeter-session polkit (CanReboot as the greeter
   user) on the real greeter.

## Eric's answers / decisions log

- 2026-10-10: name `porter` OK (getporter.org's CNAB CLI shares the name; not
  in Guix, different domain; accepted). Form on Dell `HDMI-A-3`, configurable;
  background on both. Card style from old gtkgreet CSS; `library.jpg` default
  background. Clock + date. Remember last user/session. Wayland only. No idle
  policy. GPL-3.0-or-later, own GitHub repo, package in personal channel.
- 2026-10-10: keep gtkgreet's card color rgba(50,50,50,0.5) (the built-in
  default). Reserve space for the error line. Go ahead with phase 2.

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
