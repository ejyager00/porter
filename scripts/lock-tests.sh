#!/bin/sh
# End-to-end tests for "porter lock" in a headless sway, one fresh sway per
# test. Screen states (test-lib.sh): covered = locked, bare = unlocked, red =
# abandoned lock (porter died).
#
#   guix shell -m manifest.scm -- scripts/lock-tests.sh [TEST...]
. "$(dirname "$0")/test-lib.sh"

# PAM service that accepts any password, read via the hidden --pam-confdir.
pamdir=$root/build/pam
mkdir -p "$pamdir"
echo "auth required $GUIX_ENVIRONMENT/lib/security/pam_permit.so" > "$pamdir/porter-test"
echo "auth required $GUIX_ENVIRONMENT/lib/security/pam_deny.so" > "$pamdir/porter-deny"

end() {
	pkill -USR1 -f -- "--log-file $log" 2> /dev/null
	sleep 0.3
	stop_sway
}

lock() { # lock [ARGS...] in the background
	$porter lock --config scripts/test.ini --log-file "$log" "$@" > /dev/null 2>&1 &
}

test_unlock_with_password() {
	begin
	lock --pam-service porter-test --pam-confdir "$pamdir"
	check "locks both outputs" wait_state 0 covered
	check "second output locked" wait_state 1920 covered
	$h type 'anything\n'
	check "correct password unlocks" wait_state 0 bare
	check "exits after unlock" wait_log "porter lock exiting"
	end
}

test_wrong_password() {
	begin
	lock --pam-service porter-deny --pam-confdir "$pamdir"
	wait_state 0 covered
	$h type 'nope\n'
	check "wrong password logged" wait_log "authentication failed"
	check "still locked" wait_state 0 covered
	end
}

test_daemonize() {
	begin
	# Run with stdin/stdout/stderr closed so pipe2() lands on fds 0-2.
	$porter lock -f --config scripts/test.ini --log-file "$log" <&- >&- 2>&-
	rc=$?
	check "lock -f exits 0 (closed stdio)" [ $rc -eq 0 ]
	# Sway blanks locked outputs black until the first frame, which looks
	# like "unlocked" here; the already-locked check below proves the lock.
	check "lock UI shows after lock -f returns" wait_state 0 covered
	check "daemonized locker still logs (closed stdio)" wait_log "locked"
	out=$($porter lock -f --config scripts/test.ini --log-file "$log" 2>&1)
	rc=$?
	check "second lock -f exits 0" [ $rc -eq 0 ]
	check "second lock -f says already locked" [ -n "$(echo "$out" | grep 'already locked')" ]
	end
}

test_crash_recovery() {
	begin
	lock
	wait_state 0 covered
	pkill -KILL -f -- "--log-file $log"
	check "killed locker leaves session locked (red)" wait_state 0 red
	lock --pam-service porter-test --pam-confdir "$pamdir"
	check "new locker replaces abandoned lock" wait_state 0 covered
	$h type 'x\n'
	check "and unlocks" wait_state 0 bare
	end
}

test_hotplug() {
	begin
	lock
	wait_state 1920 covered
	check "form starts on HEADLESS-2" wait_log "form on HEADLESS-2"
	$h msg output HEADLESS-2 unplug > /dev/null
	check "form moves to HEADLESS-1 on unplug" wait_log "form on HEADLESS-1"
	$h msg create_output > /dev/null
	check "new output gets a lock surface" wait_log "monitor connector is HEADLESS-3"
	check "new output is covered" wait_state 1920 covered
	end
}

test_form_output_appears() {
	begin
	sed 's/^form-output=.*/form-output=HEADLESS-3/' scripts/test.ini > "$state/late.ini"
	$porter lock --config "$state/late.ini" --log-file "$log" > /dev/null 2>&1 &
	wait_state 0 covered
	check "form falls back to HEADLESS-1" wait_log "form on HEADLESS-1"
	$h msg create_output > /dev/null
	check "form moves to HEADLESS-3 when it appears" wait_log "form on HEADLESS-3"
	end
}

run_tests "unlock_with_password wrong_password daemonize crash_recovery hotplug form_output_appears" "$@"
