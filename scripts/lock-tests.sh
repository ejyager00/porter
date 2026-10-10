#!/bin/sh
# End-to-end tests for "porter lock" in a headless sway. Each test gets a
# fresh sway. Lock state is read from one pixel per output: black = unlocked
# (empty desktop), red = abandoned lock (porter died), anything else = locked.
#
#   guix shell -m manifest.scm -- scripts/lock-tests.sh [TEST...]
set -u

root=$(cd "$(dirname "$0")/.." && pwd)
cd "$root"
h=scripts/headless.sh
state=build/headless
porter=build/porter
failures=0

# PAM service that accepts any password, read via the hidden --pam-confdir.
pamdir=$root/build/pam
mkdir -p "$pamdir"
echo "auth required $GUIX_ENVIRONMENT/lib/security/pam_permit.so" > "$pamdir/porter-test"
echo "auth required $GUIX_ENVIRONMENT/lib/security/pam_deny.so" > "$pamdir/porter-deny"

begin() {
	$h start > /dev/null || exit 1
	. "$state/env"
	export XDG_RUNTIME_DIR WAYLAND_DISPLAY SWAYSOCK
	export G_MESSAGES_DEBUG=porter GSK_RENDERER=cairo
	log=$state/lock.log
	rm -f "$log"
}

end() {
	pkill -USR1 -f "$porter lock" 2> /dev/null
	sleep 0.3
	$h stop
	sleep 0.3
}

# lock_state X: state of the output whose left edge is at x=X
lock_state() {
	case "$(grim -t ppm -g "$(($1 + 960)),540 1x1" - 2> /dev/null | tail -c 3 | od -An -tu1 | tr -s ' ' | sed 's/^ //')" in
	"0 0 0") echo unlocked ;;
	"255 0 0") echo abandoned ;;
	"") echo none ;;
	*) echo locked ;;
	esac
}

wait_state() { # wait_state X STATE (up to 5 s)
	i=0
	while [ "$(lock_state "$1")" != "$2" ]; do
		i=$((i + 1))
		[ $i -gt 50 ] && return 1
		sleep 0.1
	done
}

wait_log() { # wait_log PATTERN (up to 5 s)
	i=0
	until grep -q "$1" "$log" 2> /dev/null; do
		i=$((i + 1))
		[ $i -gt 50 ] && return 1
		sleep 0.1
	done
}

check() { # check DESCRIPTION COMMAND...
	desc=$1
	shift
	if "$@"; then
		echo "  ok    $desc"
	else
		echo "  FAIL  $desc"
		failures=$((failures + 1))
	fi
}

lock() { # lock [ARGS...] in the background
	$porter lock --config scripts/test.ini --log-file "$log" "$@" > /dev/null 2>&1 &
}

test_unlock_with_password() {
	begin
	lock --pam-service porter-test --pam-confdir "$pamdir"
	check "locks both outputs" wait_state 0 locked
	check "second output locked" wait_state 1920 locked
	$h type 'anything\n'
	check "correct password unlocks" wait_state 0 unlocked
	check "exits after unlock" wait_log "porter lock exiting"
	end
}

test_wrong_password() {
	begin
	lock --pam-service porter-deny --pam-confdir "$pamdir"
	wait_state 0 locked
	$h type 'nope\n'
	check "wrong password logged" wait_log "authentication failed"
	check "still locked" wait_state 0 locked
	end
}

test_daemonize() {
	begin
	$porter lock -f --config scripts/test.ini --log-file "$log" > /dev/null 2>&1
	rc=$?
	check "lock -f exits 0" [ $rc -eq 0 ]
	# Sway blanks locked outputs black until the first frame, which looks
	# like "unlocked" here; the already-locked check below proves the lock.
	check "lock UI shows after lock -f returns" wait_state 0 locked
	out=$($porter lock -f --config scripts/test.ini --log-file "$log" 2>&1)
	rc=$?
	check "second lock -f exits 0" [ $rc -eq 0 ]
	check "second lock -f says already locked" [ -n "$(echo "$out" | grep 'already locked')" ]
	end
}

test_crash_recovery() {
	begin
	lock
	wait_state 0 locked
	pkill -KILL -f "$porter lock"
	check "killed locker leaves session locked (red)" wait_state 0 abandoned
	lock --pam-service porter-test --pam-confdir "$pamdir"
	check "new locker replaces abandoned lock" wait_state 0 locked
	$h type 'x\n'
	check "and unlocks" wait_state 0 unlocked
	end
}

test_hotplug() {
	begin
	lock
	wait_state 1920 locked
	check "form starts on HEADLESS-2" wait_log "form on HEADLESS-2"
	$h msg output HEADLESS-2 unplug > /dev/null
	check "form moves to HEADLESS-1 on unplug" wait_log "form on HEADLESS-1"
	$h msg create_output > /dev/null
	check "new output gets a lock surface" wait_log "monitor connector is HEADLESS-3"
	check "new output is covered" wait_state 1920 locked
	end
}

test_form_output_appears() {
	begin
	sed 's/^form-output=.*/form-output=HEADLESS-3/' scripts/test.ini > "$state/late.ini"
	$porter lock --config "$state/late.ini" --log-file "$log" > /dev/null 2>&1 &
	wait_state 0 locked
	check "form falls back to HEADLESS-1" wait_log "form on HEADLESS-1"
	$h msg create_output > /dev/null
	check "form moves to HEADLESS-3 when it appears" wait_log "form on HEADLESS-3"
	end
}

tests=${*:-unlock_with_password wrong_password daemonize crash_recovery hotplug form_output_appears}
meson compile -C build > /dev/null || exit 1
for t in $tests; do
	echo "$t"
	"test_$t"
done
[ $failures -eq 0 ] && echo "all passed" || echo "$failures failed"
[ $failures -eq 0 ]
