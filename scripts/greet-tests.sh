#!/bin/sh
# End-to-end tests for "porter greet" in a headless sway against
# build/mock-greetd, one fresh sway per test. Nothing is logged in: the mock
# only records the start_session request. Screen states (test-lib.sh):
# covered = greeter showing, bare = greeter gone.
#
#   guix shell -m manifest.scm -- scripts/greet-tests.sh [TEST...]
. "$(dirname "$0")/test-lib.sh"

me=$(id -un)
shell=$(getent passwd "$me" | cut -d: -f7)

greet_begin() { # greet_begin [MOCK-ARGS...]
	begin
	rm -rf "$state/state"
	glog=$state/greetd.log
	sock=$state/greetd.sock
	rm -f "$glog"
	build/mock-greetd --user "$me:secret" "$@" "$sock" "$glog" &
	mock_pid=$!
	wait_grep listening "$glog" || echo "  mock-greetd didn't start"
}

greet() { # greet [CONFIG] in the background
	GREETD_SOCK=$sock $porter greet --config "${1:-scripts/test.ini}" --log-file "$log" > /dev/null 2>&1 &
	greet_pid=$!
	wait_log "form on" || echo "  greeter didn't show"
}

end() {
	kill "$greet_pid" "$mock_pid" 2> /dev/null
	wait "$greet_pid" "$mock_pid" 2> /dev/null
	stop_sway
}

# config_with SECTION-LINES...: test.ini plus extra [greeter] keys
config_with() {
	{ cat scripts/test.ini; printf '%s\n' "$@"; } > "$state/extra.ini"
	echo "$state/extra.ini"
}

started() { # started JSON-FRAGMENT: the mock got a start_session containing it
	wait_grep '> {"type":"start_session"' "$glog" &&
		grep '> {"type":"start_session"' "$glog" | grep -qF -- "$1"
}

runs() { # runs WORD...: greetd's sh would exec exactly this argv (the mock's "= " line)
	wait_grep '^= ' "$glog" &&
		grep -qxF -- "= $(printf '[%s]' "$@")" "$glog"
}

test_login() {
	greet_begin
	greet
	check "covers both outputs" wait_state 0 covered
	check "second output covered" wait_state 1920 covered
	$h type "$me\nsecret\n"
	check "creates a session for the typed user" wait_grep "\"username\":\"$me\"" "$glog"
	check "starts the first session via the login shell" \
		runs "$shell" -l -c "exec alpha-session"
	check "sets XDG_SESSION_DESKTOP" started '"XDG_SESSION_DESKTOP=alpha"'
	check "sets XDG_SESSION_TYPE" started '"XDG_SESSION_TYPE=wayland"'
	wait_exit "$greet_pid"
	check "greeter exits 0" [ "$rc" = 0 ]
	check "remembers the user" grep -qx "user=$me" "$state/state/state.ini"
	check "remembers the session" grep -qx "session=alpha" "$state/state/state.ini"
	check "greeter gone from the screen" wait_state 0 bare
	end
}

test_wrong_password() {
	greet_begin
	greet
	$h type "$me\nnope\n"
	check "greetd reports auth_error" wait_grep '"error_type":"auth_error"' "$glog"
	check "greeter cancels the session" wait_grep '> {"type":"cancel_session"}' "$glog"
	check "greeter logs the failure" wait_log "login failed for $me"
	check "still showing" wait_state 1920 covered
	sleep 0.3
	$h type 'secret\n'
	check "then the right password works" runs "$shell" -l -c "exec alpha-session"
	end
}

test_remembers_last() {
	greet_begin
	mkdir -p "$state/state"
	printf '[last]\nuser=%s\nsession=beta\n' "$me" > "$state/state/state.ini"
	greet
	$h type 'secret\n'
	check "logs in the remembered user" wait_grep "\"username\":\"$me\"" "$glog"
	check "starts the remembered session, field codes stripped" \
		runs "$shell" -l -c "exec beta-session --flag 'two words'"
	check "sets XDG_CURRENT_DESKTOP from DesktopNames" started '"XDG_CURRENT_DESKTOP=Beta:Shared"'
	end
}

test_default_session_no_login_shell() {
	greet_begin
	greet "$(config_with default-session=beta login-shell=false "default-user=$me")"
	$h type 'secret\n'
	check "runs Exec= directly" runs beta-session --flag "two words"
	end
}

test_info_message() {
	greet_begin --info "Welcome back"
	greet
	$h type "$me\nsecret\n"
	check "logs the PAM info message" wait_log "pam info: Welcome back"
	check "still logs in" runs "$shell" -l -c "exec alpha-session"
	end
}

test_start_error() {
	greet_begin --start-error
	greet
	$h type "$me\nsecret\n"
	check "start failure is logged" wait_log "mock start failure"
	check "session cancelled" wait_grep '> {"type":"cancel_session"}' "$glog"
	sleep 0.5
	check "greeter keeps running" kill -0 "$greet_pid"
	end
}

test_hotplug() {
	greet_begin
	greet
	check "form starts on HEADLESS-2" wait_log "form on HEADLESS-2"
	$h msg output HEADLESS-2 unplug > /dev/null
	check "form moves to HEADLESS-1 on unplug" wait_log "form on HEADLESS-1"
	sleep 0.3
	$h type "$me\nsecret\n"
	check "keyboard follows the form" runs "$shell" -l -c "exec alpha-session"
	end
}

test_hotplug_add() {
	greet_begin
	greet
	$h msg create_output > /dev/null
	check "new output gets a surface" wait_log "monitor connector is HEADLESS-3"
	check "HEADLESS-3 covered" wait_state 3840 covered
	$h msg output HEADLESS-2 unplug > /dev/null
	check "form moves off the unplugged output" wait_log "form on HEADLESS-1"
	check "HEADLESS-3, now at x=1920, still covered" wait_state 1920 covered
	end
}

test_no_greetd() {
	begin
	env -u GREETD_SOCK $porter greet --config scripts/test.ini --log-file "$log" > /dev/null 2>&1
	rc=$?
	check "exits 1 without GREETD_SOCK" [ "$rc" = 1 ]
	check "says why" grep -q "GREETD_SOCK is not set" "$log"
	stop_sway
}

run_tests "login wrong_password remembers_last default_session_no_login_shell info_message start_error hotplug hotplug_add no_greetd" "$@"
