#!/bin/sh
# Headless sway with two 1920x1080 outputs (HEADLESS-1, HEADLESS-2) for
# testing porter without touching the live session. Run inside the dev
# environment: guix shell -m manifest.scm -- scripts/headless.sh ...
#
#   scripts/headless.sh start          start sway (state in build/headless)
#   scripts/headless.sh run CMD...     run CMD in the background against it
#   scripts/headless.sh type TEXT      type TEXT (wtype; \n for Return)
#   scripts/headless.sh shot NAME      grim every output to build/shots/NAME-<output>.png
#   scripts/headless.sh msg ARGS...    swaymsg
#   scripts/headless.sh stop           exit sway
set -eu

root=$(cd "$(dirname "$0")/.." && pwd)
state=$root/build/headless
runtime=$state/run
shots=$root/build/shots

load_env() {
	[ -f "$state/env" ] || { echo "headless sway not running" >&2; exit 1; }
	. "$state/env"
	export XDG_RUNTIME_DIR WAYLAND_DISPLAY SWAYSOCK
}

wait_for() { # wait_for TEST-ARGS... (up to 5 s)
	i=0
	until test "$@"; do
		i=$((i + 1))
		[ $i -gt 50 ] && return 1
		sleep 0.1
	done
}

case "${1:-}" in
start)
	[ -f "$state/env" ] && { echo "already running; stop first" >&2; exit 1; }
	mkdir -p "$runtime" && chmod 700 "$runtime"
	cat > "$state/sway.conf" <<CONF
output HEADLESS-1 resolution 1920x1080 position 0 0
output HEADLESS-2 resolution 1920x1080 position 1920 0
default_border none
exec swaymsg create_output
exec sh -c 'printf "WAYLAND_DISPLAY=%s\nSWAYSOCK=%s\n" "\$WAYLAND_DISPLAY" "\$SWAYSOCK" > "\$1"' _ "$state/env.tmp"
CONF
	XDG_RUNTIME_DIR=$runtime WLR_BACKENDS=headless WLR_RENDERER=pixman \
		WLR_LIBINPUT_NO_DEVICES=1 \
		setsid sway -c "$state/sway.conf" > "$state/sway.log" 2>&1 &
	wait_for -f "$state/env.tmp" || { echo "sway failed; see $state/sway.log" >&2; exit 1; }
	{ cat "$state/env.tmp"; echo "XDG_RUNTIME_DIR=$runtime"; } > "$state/env"
	rm "$state/env.tmp"
	load_env
	i=0
	while [ "$(swaymsg -t get_outputs -r | grep -c '"name": "HEADLESS')" -lt 2 ]; do
		i=$((i + 1))
		[ $i -gt 50 ] && { echo "second output didn't appear; see $state/sway.log" >&2; exit 1; }
		sleep 0.1
	done
	echo "started: $WAYLAND_DISPLAY"
	;;
run)
	shift
	load_env
	name=$(basename "$1")
	GSK_RENDERER=${GSK_RENDERER:-cairo} "$@" > "$state/$name.log" 2>&1 &
	echo "$!" > "$state/$name.pid"
	echo "log: $state/$name.log"
	;;
type)
	load_env
	printf '%b' "$2" | wtype -
	;;
shot)
	load_env
	mkdir -p "$shots"
	for output in HEADLESS-1 HEADLESS-2; do
		grim -o "$output" "$shots/$2-$output.png"
		echo "$shots/$2-$output.png"
	done
	;;
msg)
	shift
	load_env
	swaymsg "$@"
	;;
stop)
	load_env
	swaymsg exit > /dev/null 2>&1 || true
	rm -f "$state/env"
	;;
*)
	sed -n '2,13p' "$0" >&2
	exit 1
	;;
esac
