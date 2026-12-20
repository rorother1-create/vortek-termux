#!/data/data/com.termux/files/usr/bin/bash
# Start Termux:X11 and the Vortek server, then run a Vulkan app on it.
#   termux/start-x11.sh                 # runs: vkcube --wsi xlib
#   termux/start-x11.sh vkcube --wsi xlib --c 300  # or any other Vulkan/X11 program
#
# X11 is forced for apps (WAYLAND_DISPLAY unset, SDL/GTK/Qt/... pointed at X11); VORTEK_FORCE_X11=0 disables that.
#
# Extra vortek-server options can be passed via VORTEK_SERVER_ARGS, e.g.
#   VORTEK_SERVER_ARGS="--max-fps 30 --vk-version 1.1" termux/start-x11.sh
set -u
export PREFIX="${PREFIX:-/data/data/com.termux/files/usr}"
export PATH="$PREFIX/bin:$PATH"
HERE="$(cd "$(dirname "$0")" && pwd)"
if [ -f "$HERE/vortek-env.sh" ]; then
    . "$HERE/vortek-env.sh"                    # running from the source tree
else
    . "$PREFIX/share/vortek/vortek-env.sh"     # installed as $PREFIX/bin/vortek-x11
fi

# 1. X server
# The Termux:X11 server always runs as a process named "termux-x11" (README: `pkill -f termux-x11`), and its
# socket is $TMPDIR/.X11-unix/X<n> (TMPDIR defaults to $PREFIX/tmp in cmdentrypoint.cpp).
# Set VORTEK_SKIP_X11=1 if you start it yourself (e.g. `termux-x11 -displayfd 3`).
# VORTEK_X11_ARGS is passed through, e.g. "-force-bgra" (swapped colours) or "-legacy-drawing" (black screen).
_num="${DISPLAY#:}"; _num="${_num%%.*}"
X_SOCKET="${TMPDIR:-$PREFIX/tmp}/.X11-unix/X${_num}"
if [ -z "${VORTEK_SKIP_X11:-}" ] && ! pgrep -x termux-x11 >/dev/null 2>&1; then
    termux-x11 "$DISPLAY" ${VORTEK_X11_ARGS:-} >/dev/null 2>&1 &
fi
for _ in $(seq 1 100); do [ -S "$X_SOCKET" ] && break; sleep 0.1; done
if [ ! -S "$X_SOCKET" ] && [ -z "${VORTEK_ALLOW_NO_DISPLAY:-}" ]; then
    # Vulkan apps present into an X11 window (Xlib or XCB surface), so without a display nothing can work.
    echo "error: no X display: $X_SOCKET not found. Start Termux:X11 (termux-x11 $DISPLAY) or set VORTEK_ALLOW_NO_DISPLAY=1." >&2
    exit 1
fi
am start --user 0 -n com.termux.x11/com.termux.x11.MainActivity >/dev/null 2>&1 || \
    echo "note: open the Termux:X11 app manually to see the display."

# 2. Vortek server
SERVER_PID=""
if [ ! -S "$VORTEK_SERVER_PATH" ] || ! pgrep -x vortek-server >/dev/null 2>&1; then
    SERVER_FLAGS="--require-display"
    [ -n "${VORTEK_ALLOW_NO_DISPLAY:-}" ] && SERVER_FLAGS=""
    vortek-server --socket "$VORTEK_SERVER_PATH" $SERVER_FLAGS ${VORTEK_SERVER_ARGS:-} &
    SERVER_PID=$!
    for _ in $(seq 1 30); do [ -S "$VORTEK_SERVER_PATH" ] && break; sleep 0.1; done
fi
[ -S "$VORTEK_SERVER_PATH" ] || { echo "error: vortek-server did not start" >&2; exit 1; }
[ -n "$SERVER_PID" ] && trap 'kill $SERVER_PID 2>/dev/null' EXIT

# 3. App (default demo: vkcube on the Xlib surface, the only window-system surface Vortek offers)
if [ $# -eq 0 ]; then
    set -- vkcube --wsi xlib
fi
"$@"
