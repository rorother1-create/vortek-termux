#!/usr/bin/env bash
# End-to-end smoke test of client <-> server without a GPU or an X server.
# Run after termux/build.sh, or via `meson test -C build e2e`:  termux/test/e2e.sh [build-dir]
#
# Part 1: a manually started server.   Part 2: the client library starting the server by itself.
# Part 3: which devices the app is shown (system GPU first, software renderers hidden).
set -u
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
BUILD="${1:-$ROOT/build}"
TMP="$(mktemp -d)"
SERVER="$BUILD/vortek-server"
LIB="$BUILD/libvulkan_vortek.so"
SERVER_PID=""

# pids of the servers using a given socket (the client starts them as "vortek-server --socket <path> ...")
server_pids() { pgrep -f -- "vortek-server --socket $1" 2>/dev/null; }
cleanup() {
    [ -n "$SERVER_PID" ] && kill "$SERVER_PID" 2>/dev/null
    for s in "$TMP"/*.sock; do [ -e "$s" ] || continue; server_pids "$s" | xargs -r kill 2>/dev/null; done
    rm -rf "$TMP"
}
trap cleanup EXIT

for f in "$SERVER" "$LIB"; do
    [ -e "$f" ] || { echo "missing $f - build first"; exit 2; }
done

cc -shared -fPIC -I"$ROOT/include" -o "$TMP/libfakevk.so" "$ROOT/termux/test/e2e/fakevk.c" || exit 2
cc -I"$ROOT/include" -DVK_USE_PLATFORM_XLIB_KHR -DVK_USE_PLATFORM_XCB_KHR -o "$TMP/client_test" "$ROOT/termux/test/e2e/client_test.c" -ldl || exit 2

wait_gone() {   # wait_gone <socket> <seconds>: wait until no server uses it and the socket is removed
    for _ in $(seq 1 $(($2 * 10))); do
        [ -z "$(server_pids "$1")" ] && [ ! -e "$1" ] && return 0
        sleep 0.1
    done
    return 1
}

# ------------------------------------------------------------------ part 1: manual server
SOCK="$TMP/manual.sock"
"$SERVER" --libvulkan "$TMP/libfakevk.so" --socket "$SOCK" --vk-version 1.3 &
SERVER_PID=$!
for _ in $(seq 1 50); do [ -S "$SOCK" ] && break; sleep 0.1; done
[ -S "$SOCK" ] || { echo "FAIL: server did not start"; exit 1; }

export VORTEK_NO_AUTOSTART=1   # part 1 must not depend on auto-start
VORTEK_SERVER_PATH="$SOCK" "$TMP/client_test" "$LIB" 1  || exit 1
VORTEK_SERVER_PATH="$SOCK" "$TMP/client_test" "$LIB" 50 || exit 1

# a second server for the same socket must refuse to run (single instance) and leave the first one alone
second="$("$SERVER" --libvulkan "$TMP/libfakevk.so" --socket "$SOCK" 2>&1)"; rc=$?
{ [ $rc -eq 0 ] && echo "$second" | grep -q "already running"; } || { echo "FAIL: second server was not refused ($rc: $second)"; exit 1; }
VORTEK_SERVER_PATH="$SOCK" "$TMP/client_test" "$LIB" 5 || { echo "FAIL: first server broken by the second"; exit 1; }
echo "PASS: single-instance lock"
kill "$SERVER_PID"; wait "$SERVER_PID" 2>/dev/null; SERVER_PID=""
unset VORTEK_NO_AUTOSTART

# ------------------------------------------------------------------ part 2: the client starts the server
export VORTEK_SERVER_BIN="$SERVER"
export VORTEK_SERVER_ARGS="--libvulkan $TMP/libfakevk.so"

# 2a: first use starts the server; it exits by itself once idle
A="$TMP/auto.sock"
[ -z "$(server_pids "$A")" ] || { echo "FAIL: unexpected server"; exit 1; }
VORTEK_SERVER_PATH="$A" VORTEK_AUTOSTART_IDLE=2 "$TMP/client_test" "$LIB" 1 || { echo "FAIL: auto-start"; exit 1; }
[ -n "$(server_pids "$A")" ] || { echo "FAIL: no server running after auto-start"; exit 1; }
[ -f "$TMP/server.log" ] || [ -f "$TMP/auto.sock.log" ] || true
wait_gone "$A" 12 || { echo "FAIL: auto-started server did not exit when idle"; exit 1; }
echo "PASS: auto-start on first use, idle exit"

# 2b: six apps starting at once on a cold system must end up with exactly one server
B="$TMP/race.sock"
pids=""
for i in 1 2 3 4 5 6; do
    VORTEK_SERVER_PATH="$B" VORTEK_AUTOSTART_IDLE=6 "$TMP/client_test" "$LIB" 1 > "$TMP/race$i.log" 2>&1 &
    pids="$pids $!"
done
failed=0; for p in $pids; do wait "$p" || failed=1; done
[ $failed -eq 0 ] || { echo "FAIL: a client failed during the concurrent cold start"; cat "$TMP"/race*.log; exit 1; }
count="$(server_pids "$B" | wc -l)"
[ "$count" -eq 1 ] || { echo "FAIL: expected exactly 1 server after the race, found $count"; exit 1; }
echo "PASS: 6 concurrent cold starts -> 1 server"
server_pids "$B" | xargs -r kill; wait_gone "$B" 5

# 2c: VORTEK_NO_AUTOSTART really disables it
C="$TMP/off.sock"
if VORTEK_SERVER_PATH="$C" VORTEK_NO_AUTOSTART=1 "$TMP/client_test" "$LIB" 1 >/dev/null 2>&1; then
    echo "FAIL: client succeeded although there is no server and auto-start is disabled"; exit 1
fi
[ -z "$(server_pids "$C")" ] || { echo "FAIL: a server was started although VORTEK_NO_AUTOSTART=1"; exit 1; }
echo "PASS: VORTEK_NO_AUTOSTART disables auto-start"

# 2d: a stale socket file (server killed -9) must not prevent the next start
D="$TMP/stale.sock"
python3 -c "import socket; s = socket.socket(socket.AF_UNIX); s.bind('$D'); s.close()" 2>/dev/null || { echo "(skipping stale-socket test: no python3)"; echo "e2e OK"; exit 0; }
[ -e "$D" ] || { echo "FAIL: test setup: no stale socket file"; exit 1; }
VORTEK_SERVER_PATH="$D" VORTEK_AUTOSTART_IDLE=2 "$TMP/client_test" "$LIB" 1 >/dev/null || { echo "FAIL: stale socket blocked the start"; exit 1; }
echo "PASS: auto-start over a stale socket file"
wait_gone "$D" 12


# ------------------------------------------------------------------ part 3: which devices the app is shown
unset VORTEK_SERVER_BIN VORTEK_SERVER_ARGS
export VORTEK_NO_AUTOSTART=1
devcase=0
check_devices() {   # check_devices <label> <FAKEVK_DEVICES|-> <expected count> <expected first|-> [server options...]
    local label="$1" fake="$2" count="$3" first="$4"; shift 4
    devcase=$((devcase + 1))
    local sock="$TMP/dev$devcase.sock" pid first_arg=()
    [ "$first" != "-" ] && first_arg=(--first "$first")
    if [ "$fake" = "-" ]; then
        "$SERVER" --libvulkan "$TMP/libfakevk.so" --socket "$sock" "$@" >"$TMP/dev$devcase.log" 2>&1 &
    else
        FAKEVK_DEVICES="$fake" "$SERVER" --libvulkan "$TMP/libfakevk.so" --socket "$sock" "$@" >"$TMP/dev$devcase.log" 2>&1 &
    fi
    pid=$!
    for _ in $(seq 1 50); do [ -S "$sock" ] && break; sleep 0.1; done
    if VORTEK_SERVER_PATH="$sock" "$TMP/client_test" "$LIB" 1 --devices "$count" "${first_arg[@]}" >"$TMP/dev$devcase.out" 2>&1; then
        echo "PASS: devices: $label"
    else
        echo "FAIL: devices: $label"; cat "$TMP/dev$devcase.out" "$TMP/dev$devcase.log"; kill "$pid" 2>/dev/null; exit 1
    fi
    kill "$pid" 2>/dev/null; wait "$pid" 2>/dev/null
}
# default fake list: llvmpipe (software), Adreno (GPU), lavapipe (software)
check_devices "software renderers listed around the GPU are hidden"      - 1 Adreno
check_devices "--allow-software: GPU first, the software ones after it"  - 3 Adreno --allow-software
check_devices "--device llvmpipe picks it on purpose"                    - 1 llvmpipe --device llvmpipe
check_devices "--device 2 picks by driver index"                         - 1 lavapipe --device 2
check_devices "--device with an unknown name falls back to the GPU"      - 1 Adreno --device nvidia
check_devices "GPU listed last"        "llvmpipe:cpu;lavapipe:cpu;Mali-G78:gpu" 1 Mali
check_devices "only software: still one device for the app" "llvmpipe:cpu" 1 llvmpipe
check_devices "two real GPUs + software: both GPUs, driver order kept" "llvmpipe:cpu;Turnip Adreno:gpu;Mali-G78:gpu" 2 Turnip
grep -q "GPU: Adreno" "$TMP/dev1.log" || { echo "FAIL: the chosen GPU was not logged"; cat "$TMP/dev1.log"; exit 1; }
grep -q "WARNING no GPU found" "$TMP/dev7.log" || { echo "FAIL: no warning when only software renderers exist"; cat "$TMP/dev7.log"; exit 1; }
echo "PASS: server logs the chosen GPU and warns when there is none"
grep -q "BCn textures:" "$TMP/dev1.log" || { echo "FAIL: the BCn decision was not logged"; cat "$TMP/dev1.log"; exit 1; }
"$SERVER" --libvulkan "$TMP/libfakevk.so" --socket "$TMP/bad.sock" --bcn sometimes >/dev/null 2>&1; [ $? -eq 2 ] || { echo "FAIL: invalid --bcn accepted"; exit 1; }
out="$("$SERVER" --socket "$TMP/bad.sock" --driver no-such-driver --driver-strict 2>&1)"; rc=$?
{ [ $rc -ne 0 ] && echo "$out" | grep -q "driver not found"; } || { echo "FAIL: --driver-strict with an unknown driver ($rc: $out)"; exit 1; }
"$SERVER" --libvulkan "$TMP/libfakevk.so" --socket "$TMP/bad.sock" --x11-present sometimes >/dev/null 2>&1; [ $? -eq 2 ] || { echo "FAIL: invalid --x11-present accepted"; exit 1; }
echo "PASS: BCn decision logged; bad --bcn and unknown --driver --driver-strict are refused"

echo "e2e OK"
