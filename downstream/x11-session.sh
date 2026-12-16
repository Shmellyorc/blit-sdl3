#!/usr/bin/env bash
# Xvfb provides a server. Fullscreen qualification also needs an EWMH window manager.
set -euo pipefail
openbox >"${RUNNER_TEMP:-/tmp}/blit-sdl-openbox-$$.log" 2>&1 &
wm=$!
trap 'kill "$wm" 2>/dev/null || true; wait "$wm" 2>/dev/null || true' EXIT
for attempt in {1..50}; do
    if xprop -root _NET_SUPPORTING_WM_CHECK | grep -q 'window id'; then
        "$@"
        exit
    fi
    kill -0 "$wm"
    sleep 0.1
done
echo 'Openbox failed to register with the X11 server.' >&2
exit 1
