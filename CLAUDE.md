# porter — agent notes

Combined greetd greeter + Wayland screen locker in C/GTK4. Eric directs; the
agent designs and codes.

**Resume here:** read `docs/STATUS.md` (phase checklist, next steps, decisions
log), then `docs/DESIGN.md` (architecture and rationale). Keep both current:
update STATUS.md whenever a step finishes or a decision is made, so work can
resume cleanly after a usage-limit cutoff.

## Build

All tooling comes from `manifest.scm`; never `guix install` anything.

    guix shell -m manifest.scm -- meson setup build     # once
    guix shell -m manifest.scm -- meson compile -C build

## Try it

    ./build/porter preview                  # windowed, on the live desktop
    ./build/porter preview --as=lock

Headless testing (no effect on Eric's screen), all inside
`guix shell -m manifest.scm -- sh -c '...'`:

    scripts/headless.sh start               # sway, outputs HEADLESS-1/2
    scripts/headless.sh run build/porter preview --fullscreen --config build/eric.ini
    scripts/headless.sh type 'wrong\n'      # wtype into the focused surface
    scripts/headless.sh shot NAME           # build/shots/NAME-HEADLESS-{1,2}.png
    scripts/headless.sh stop

Sway focuses HEADLESS-1 at startup; `scripts/test.ini` puts the form on
HEADLESS-2, so typed keys exercise the cross-monitor key forwarding.
`build/eric.ini` (untracked) is test.ini plus Eric's background. For a crop,
source `build/headless/env` and run `grim -g "X,Y WxH"` (HEADLESS-2 starts at
x=1920). Check a screenshot by Reading the PNG.

Preview mode fakes auth: the password `wrong` fails, anything else succeeds.

Lock-mode end-to-end tests (fresh headless sway per test; run after any
change to lock/stage/form):

    guix shell -m manifest.scm -- scripts/lock-tests.sh [TEST...]

They use a throwaway PAM service via the hidden `--pam-confdir` option
(pam_permit / pam_deny), so no real password is involved.

Both suites take `PORTER=/gnu/store/...-porter-.../bin/porter` to test a
packaged binary instead of `build/porter`.

Greeter end-to-end tests (run after any change to greet/greetd/stage/form):

    guix shell -m manifest.scm -- scripts/greet-tests.sh [TEST...]

They run `porter greet` against `build/mock-greetd` (tests/mock-greetd.c),
which accepts `--user NAME:PASSWORD`, logs every request/response to
`build/headless/greetd.log`, and never starts anything. Test sessions live
in `scripts/sessions/`; state goes to `build/headless/state`. Shared helpers
(screen-state probe, waits, `check`) are in `scripts/test-lib.sh`; it
resolves the repo from `$0`, so source it only from scripts in `scripts/`.

**Never click or trigger power buttons in tests.** Headless sway still talks
to the real system logind: Sleep would suspend Eric's machine.

## Rules

- Never run `porter lock` or `porter greet` against Eric's live session or
  real greetd while under development; use the headless sway harness in
  `scripts/`.
- Never `guix system reconfigure` / `guix home reconfigure`; build or
  dry-run, then stop and ask Eric.
- Nothing Guix-specific in `src/`; Guix glue belongs in `~/.guix-channel`
  and `~/.dots`.
- Code style: C11 (gnu11), tabs, GLib idioms (`g_autoptr`, `g_autofree`),
  `porter_` prefix, one module per concern.
