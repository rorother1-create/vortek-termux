#!/usr/bin/env bash
# X11 window-system test: real X server + real Vulkan driver (needs DISPLAY; not part of `meson test`).
#   termux/test/x11_wsi.sh [build-dir] [libvulkan.so]
# On a phone: start Termux:X11 first; the defaults use the Android system driver.
# On a PC: Xvfb + lavapipe works: VK_ICD_FILENAMES=.../lvp_icd.json x11_wsi.sh build .../libvulkan.so.1
set -u
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
BUILD="${1:-$ROOT/build}"
DRIVER="${2:-}"
: "${DISPLAY:?set DISPLAY to a running X server}"
TMP="$(mktemp -d)"
SERVER_PID=""
cleanup() { [ -n "$SERVER_PID" ] && kill "$SERVER_PID" 2>/dev/null; rm -rf "$TMP"; }
trap cleanup EXIT

"${CC:-cc}" -I"$ROOT/include" -DVK_USE_PLATFORM_XLIB_KHR -DVK_USE_PLATFORM_XCB_KHR \
    -o "$TMP/x11_wsi_test" "$ROOT/termux/test/x11_wsi_test.c" -lX11-xcb -lX11 -ldl || exit 2

args=(--socket "$TMP/vt.sock" --require-display)
# DRI3 is the server default (with its fallback where the X server lacks it); X11_PRESENT=copy tests XPutImage alone
[ -n "${X11_PRESENT:-}" ] && args+=(--x11-present "$X11_PRESENT")
[ -n "$DRIVER" ] && args+=(--libvulkan "$DRIVER")
"$BUILD/vortek-server" "${args[@]}" >"$TMP/server.log" 2>&1 &
SERVER_PID=$!
for _ in $(seq 1 50); do [ -S "$TMP/vt.sock" ] && break; sleep 0.1; done
[ -S "$TMP/vt.sock" ] || { echo "FAIL: server did not start"; cat "$TMP/server.log"; exit 1; }

VORTEK_SERVER_PATH="$TMP/vt.sock" VORTEK_NO_AUTOSTART=1 timeout 60 "$TMP/x11_wsi_test" "$BUILD/libvulkan_vortek.so"
rc=$?
kill -0 "$SERVER_PID" 2>/dev/null || { echo "FAIL: the server died"; cat "$TMP/server.log"; rc=1; }
grep -h "DRI3" "$TMP/server.log" | sort | uniq -c
exit $rc
