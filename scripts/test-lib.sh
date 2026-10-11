# Shared helpers for the end-to-end tests; sourced, not run. Each test gets
# a fresh headless sway (scripts/headless.sh). Screen state is read from one
# pixel per output: black = bare desktop, red = abandoned session lock,
# anything else = covered by a porter surface.
set -u

root=$(cd "$(dirname "$0")/.." && pwd)
cd "$root"
h=scripts/headless.sh
state=build/headless
porter=${PORTER:-build/porter}   # PORTER=/gnu/store/...-porter/bin/porter tests a package
failures=0

begin() {
	$h start > /dev/null || exit 1
	. "$state/env"
	export XDG_RUNTIME_DIR WAYLAND_DISPLAY SWAYSOCK
	export G_MESSAGES_DEBUG=porter GSK_RENDERER=cairo
	log=$state/porter.log
	rm -f "$log"
}

stop_sway() {
	$h stop
	sleep 0.3
}

# screen_state X: state of the output whose left edge is at x=X
screen_state() {
	case "$(grim -t ppm -g "$(($1 + 960)),540 1x1" - 2> /dev/null | tail -c 3 | od -An -tu1 | tr -s ' ' | sed 's/^ //')" in
	"0 0 0") echo bare ;;
	"255 0 0") echo red ;;
	"") echo none ;;
	*) echo covered ;;
	esac
}

wait_state() { # wait_state X STATE (up to 5 s)
	i=0
	while [ "$(screen_state "$1")" != "$2" ]; do
		i=$((i + 1))
		[ $i -gt 50 ] && return 1
		sleep 0.1
	done
}

wait_grep() { # wait_grep PATTERN FILE (up to 5 s)
	i=0
	until grep -q -- "$1" "$2" 2> /dev/null; do
		i=$((i + 1))
		[ $i -gt 50 ] && return 1
		sleep 0.1
	done
}

wait_log() { # wait_log PATTERN: porter's log
	wait_grep "$1" "$log"
}

wait_exit() { # wait_exit PID (up to 5 s); sets $rc
	i=0
	while kill -0 "$1" 2> /dev/null; do
		i=$((i + 1))
		if [ $i -gt 50 ]; then
			rc=timeout
			return 1
		fi
		sleep 0.1
	done
	wait "$1"
	rc=$?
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

run_tests() { # run_tests DEFAULT-TESTS [TEST...]
	defaults=$1
	shift
	tests=${*:-$defaults}
	meson compile -C build > /dev/null || exit 1
	for t in $tests; do
		echo "$t"
		"test_$t"
	done
	[ $failures -eq 0 ] && echo "all passed" || echo "$failures failed"
	[ $failures -eq 0 ]
}
