#!/data/data/com.termux/files/usr/bin/bash
# vortek-conf: the one command for configuring and running Vortek.  `vortek-conf -h` explains it.
set -u
PREFIX="${PREFIX:-/data/data/com.termux/files/usr}"
export PREFIX
CONF="$PREFIX/etc/vortek"               # saved settings, one value per file; vortek-server reads them
DRIVERS="$PREFIX/share/vortek/drivers"
SERVER="${VORTEK_SERVER_BIN:-$PREFIX/bin/vortek-server}"
WORK=""; STAGED=""

usage() {
    cat << 'HELP'
vortek-conf - configure and run Vortek (Vulkan on Termux:X11)

  vortek-conf -h, --help               show this help
  vortek-conf -s, --status             show the settings, the GPU in use, the server and Termux:X11
                                       (also the default with no option)

Defaults
  Frames reach Termux:X11 through DRI3 without copies, and there is no frame rate limit
  (present mode "immediate"). To limit it:  export VORTEK_SERVER_ARGS="--max-fps 60"

GPU driver
  vortek-conf --adrenotools [PATH]     use a custom driver: .zip, folder or libvulkan_*.so
                                       (asks for the location when PATH is left out)
  vortek-conf --system                 go back to the phone's own GPU driver
  vortek-conf --list                   list installed custom drivers
  vortek-conf --remove NAME            delete an installed custom driver

Settings (saved; several can be given at once)
  vortek-conf --device NAME|NUMBER     show apps only this GPU; 'auto' = the system GPU first
  vortek-conf --software on|off        also show software renderers such as llvmpipe (default: off)
  vortek-conf --bcn auto|off           enable BCn textures by patching the Adreno driver (default: auto)

Running
  vortek-conf --run [APP ARGS...]      start Termux:X11 and Vortek, then run APP (default: vkcube)
  vortek-conf --stop                   stop the Vortek server (it restarts when an app needs it)

Examples
  vortek-conf --adrenotools /sdcard/Download/turnip.zip
  vortek-conf --run vkmark
  vortek-conf --bcn off --device adreno

You do not need --run for every app: Vortek starts its server by itself when Termux:X11 is running.

Environment variables
The server reads its settings when it starts, so run 'vortek-conf --stop' after changing one.

Presentation and performance
  VORTEK_X11_PRESENT=dri3|copy   how frames reach Termux:X11 (default: dri3, zero-copy).
                                 Use copy if you get a black or broken window.
  VORTEK_SERVER_ARGS="..."       extra vortek-server options (see: vortek-server --help), e.g.
                                 "--max-fps 60" limits the frame rate (default: no limit)

Driver (these override the saved settings)
  VORTEK_DRIVER=system|NAME|DIR  GPU driver to use
  VORTEK_DRIVER_PATH=DIR[:DIR]   more folders to search for drivers by name
  VORTEK_BCN=auto|off            BCn texture patch
  VORTEK_HOOKS_DIR=DIR           adrenotools hook libraries (default: $PREFIX/lib/vortek)

Server
  VORTEK_SERVER_PATH=PATH        socket (default: $TMPDIR/.vortek/V0)
  VORTEK_SERVER_BIN=PATH         vortek-server program to start
  VORTEK_NO_AUTOSTART=1          apps never start the server themselves
  VORTEK_AUTOSTART_IDLE=SECONDS  an auto-started server exits after this long unused
                                 (default: 60, 0 = never)
  VORTEK_AUTOSTART_TIMEOUT_MS=N  how long an app waits for it to start (default: 8000)

Used by --run
  VORTEK_SKIP_X11=1              do not start Termux:X11, you start it yourself
  VORTEK_X11_ARGS="..."          options for termux-x11, e.g. "-legacy-drawing"
  VORTEK_ALLOW_NO_DISPLAY=1      continue without an X display

vortek-server options for VORTEK_SERVER_ARGS (the useful ones)
  --max-fps N                    frame cap, 0 = none (default: 0)
  --present-mode M               immediate | mailbox | fifo | fifo-relaxed (default: immediate)
  --x11-present dri3|copy        same as VORTEK_X11_PRESENT
  --vk-version 1.1|1.2|1.3       highest Vulkan version to report
  --async-pipelines              create pipelines in the background
  --verbose                      print more to the server log

Troubleshooting
  Black or broken window         export VORTEK_X11_PRESENT=copy; vortek-conf --stop
  Driver or startup problems     vortek-conf --status, then read the server log it names
  Wrong GPU picked by an app     source $PREFIX/share/vortek/vortek-env.sh

Used by vortek-env.sh and the login profile
  VORTEK_ALLOW_SOFTWARE=1        do not hide software renderers from apps
  VORTEK_FORCE_X11=0             leave toolkit variables alone (vortek-env.sh)
HELP
}

cleanup() { [ -n "$WORK" ] && rm -rf "$WORK"; [ -n "$STAGED" ] && rm -rf "$STAGED"; }
trap cleanup EXIT
die() { echo "error: $*" >&2; exit 1; }
value() { if [ -r "$CONF/$1" ]; then head -n 1 "$CONF/$1"; else echo "$2"; fi; }
stop_server() { pkill -x vortek-server 2>/dev/null; return 0; }

save() {   # save <name> <value>
    mkdir -p "$CONF" && printf '%s\n' "$2" > "$CONF/$1" || die "cannot write $CONF/$1"
    stop_server   # the next app gets a server with the new setting
}
warn_env() { [ -n "${!1:-}" ] && echo "note: $1 is set in this shell and overrides the saved setting (unset $1)."; return 0; }

list_drivers() {
    local d found=""
    for d in "$DRIVERS"/*/; do
        [ -f "$d/meta.json" ] || continue
        d="${d%/}"; echo "  ${d##*/}"; found=1
    done
    [ -n "$found" ] || echo "  (none)"
}

# The value of a server option in VORTEK_SERVER_ARGS, if it is there: server_arg --long [-s]
server_arg() {
    local word found="" take=""
    for word in ${VORTEK_SERVER_ARGS:-}; do
        if [ -n "$take" ]; then found="$word"; take=""; continue; fi
        case "$word" in
            "$1"|"${2:-$1}") take=1 ;;
            "$1"=*) found="${word#*=}" ;;
        esac
    done
    printf '%s' "$found"
}

# Asks the driver which GPU it drives (this loads it, as vortek-server would).
query_gpu() {
    local driver="$1" out code=0
    [ -x "$SERVER" ] || { echo "GPU:                unknown (vortek-server is not installed)"; return; }
    [ "$driver" != system ] && [ -d "$DRIVERS/$driver" ] && driver="$DRIVERS/$driver"
    out="$(timeout 20 "$SERVER" --check-driver "$driver" 2>/dev/null)" || code=$?
    if [ "$code" -eq 0 ] && [ -n "$out" ]; then
        printf '%s\n' "$out" | sed -e 's/^GPU: */GPU:                /' -e 's/^Driver: */Driver version:     /'
    else
        echo "GPU:                could not be queried (exit $code)"
    fi
}

status() {
    local driver present limit mode cap pid socket log line d name var found=""
    driver="${VORTEK_DRIVER:-$(value driver system)}"
    present="$(server_arg --x11-present)"; present="${present:-${VORTEK_X11_PRESENT:-dri3}}"
    case "$present" in
        dri3) present="DRI3 zero-copy (falls back to XPutImage)" ;;
        copy) present="XPutImage (copy)" ;;
    esac
    mode="$(server_arg --present-mode -p)"; cap="$(server_arg --max-fps -f)"
    if [ "${cap:-0}" -gt 0 ] 2>/dev/null; then limit="$cap fps (fifo)"
    elif [ "$mode" = fifo ]; then limit="60 fps (fifo)"
    else limit="none (${mode:-immediate})"; fi
    socket="${VORTEK_SERVER_PATH:-${TMPDIR:-$PREFIX/tmp}/.vortek/V0}"
    log="$(dirname "$socket")/server.log"
    pid="$(pgrep -x vortek-server 2>/dev/null | head -n 1)"   # before query_gpu, which runs the server program too

    echo "Vortek settings"
    echo "GPU driver:         $driver"
    query_gpu "$driver"
    echo "Device:             $(value device auto)"
    echo "Software renderers: $(value allow-software off)"
    echo "BCn patch:          ${VORTEK_BCN:-$(value bcn auto)}"
    echo "Presentation:       $present"
    echo "Frame limit:        $limit"

    echo
    echo "Running now"
    if [ -n "$pid" ]; then
        echo "Server:             running (pid $pid)"
        [ -r "/proc/$pid/cmdline" ] && echo "Server command:     $(tr '\0' ' ' < "/proc/$pid/cmdline")"
    else
        echo "Server:             not running (apps start it when needed)"
    fi
    echo "Socket:             $socket"
    if [ -r "$log" ]; then
        echo "Server log:         $log"
        line="$(grep -a -E 'presenting through|DRI3 presentation' "$log" | tail -n 1)"
        [ -n "$line" ] && echo "Last presentation:  ${line#vortek-server: }"
    fi
    if pgrep -x termux-x11 >/dev/null 2>&1; then echo "Termux:X11:         running"; else echo "Termux:X11:         not running"; fi
    echo "DISPLAY:            ${DISPLAY:-not set}"

    echo
    echo "Installed custom drivers (* = in use):"
    for d in "$DRIVERS"/*/; do
        [ -f "$d/meta.json" ] || continue
        d="${d%/}"; name="${d##*/}"; found=1
        if [ "$name" = "$driver" ]; then echo "* $name"; else echo "  $name"; fi
    done
    [ -n "$found" ] || echo "  (none)"

    found=""
    for var in $(compgen -e | grep '^VORTEK_' | sort); do
        [ -n "$found" ] || { echo; echo "Set in this shell (overrides saved settings):"; found=1; }
        echo "  $var=${!var}"
    done
    return 0
}

use_system() { save driver system; echo "Vortek now uses the phone's own GPU driver."; warn_env VORTEK_DRIVER; }

use_driver() {   # use_driver [path]
    local src="${1:-}" root name found dirs lib current
    current="$(value driver system)"
    if [ -z "$src" ]; then
        echo "Current driver: $current"
        echo "Where is the driver? (.zip, folder or libvulkan_*.so; 'system' = phone's own driver)"
        read -e -r -p "> " src || exit 1
    fi
    # tidy up what was typed or pasted: spaces, quotes, leading ~
    src="${src#"${src%%[![:space:]]*}"}"; src="${src%"${src##*[![:space:]]}"}"
    case "$src" in \'*\') src="${src#\'}"; src="${src%\'}" ;; \"*\") src="${src#\"}"; src="${src%\"}" ;; esac
    case "$src" in "~"*) src="$HOME${src#\~}" ;; esac
    [ -n "$src" ] || die "no location given"
    [ "$src" = system ] && { use_system; return; }

    if [ ! -e "$src" ]; then
        case "$src" in /sdcard/*|/storage/*) die "cannot find $src (run termux-setup-storage once to allow access)";; esac
        die "cannot find $src"
    fi
    [ -x "$SERVER" ] || die "vortek-server not found; run termux/build.sh first"

    WORK="$(mktemp -d)" || die "cannot create a temporary folder"
    mkdir "$WORK/pkg"
    name="$(basename "$src")"
    case "$src" in
        *.zip)
            command -v unzip >/dev/null 2>&1 || die "unzip is missing: pkg install unzip"
            unzip -q "$src" -d "$WORK/unz" || die "could not unpack $src"
            root="$WORK/unz"; name="${name%.zip}" ;;
        *.so)
            root="$(dirname "$src")"   # a bare library: take that file (and its meta.json if it names it)
            mkdir "$WORK/one"; cp "$src" "$WORK/one/" || die "cannot read $src"
            [ -f "$root/meta.json" ] && grep -q "\"$(basename "$src")\"" "$root/meta.json" && cp "$root/meta.json" "$WORK/one/"
            root="$WORK/one"; name="${name%.so}" ;;
        *)
            [ -d "$src" ] || die "not a .zip, folder or .so: $src"
            root="${src%/}" ;;
    esac

    # the driver folder is the one with meta.json, or failing that with a libvulkan_*.so
    found="$(find "$root" -maxdepth 2 -name meta.json -type f)"
    [ -n "$found" ] || found="$(find "$root" -maxdepth 2 \( -name 'libvulkan_*.so' -o -name 'vulkan*.so' \) -type f)"
    [ -n "$found" ] || die "no driver here (no meta.json or libvulkan_*.so) in $src"
    dirs="$(printf '%s\n' "$found" | while IFS= read -r f; do dirname "$f"; done | sort -u)"
    [ "$(printf '%s\n' "$dirs" | wc -l)" -eq 1 ] || die "more than one driver found, give one of these folders:
$dirs"
    cp -R "$dirs/." "$WORK/pkg/" || die "cannot copy the driver"
    [ -z "$(find "$WORK/pkg" -type l)" ] || die "the driver package contains symbolic links"
    chmod -R u+rwX,go-w "$WORK/pkg"
    if [ ! -f "$WORK/pkg/meta.json" ]; then   # write the meta.json the loader reads
        lib="$(cd "$WORK/pkg" && ls libvulkan_*.so vulkan*.so 2>/dev/null | head -n 1)"
        printf '{"schemaVersion":1,"name":"%s","libraryName":"%s"}\n' "${lib%.so}" "$lib" > "$WORK/pkg/meta.json"
    fi

    name="$(printf '%s' "$name" | tr -c 'A-Za-z0-9._-' '_')"
    case "$name" in ""|.|..|system|*.new) name="driver" ;; esac
    mkdir -p "$DRIVERS"
    rm -rf "$DRIVERS/$name.new" && mv "$WORK/pkg" "$DRIVERS/$name.new" || die "cannot install into $DRIVERS"
    STAGED="$DRIVERS/$name.new"

    echo "Testing the driver..."
    local tested stock
    local status=0
    tested="$("$SERVER" --check-driver "$STAGED")" || status=$?
    if [ "$status" -ne 0 ]; then
        # a crash prints nothing by itself, which leaves no clue why the driver was refused
        [ "$status" -gt 128 ] && echo "The driver test crashed (signal $((status - 128))); 'logcat -d' may show where." >&2
        die "this driver does not work here; nothing was changed (still using: $current)"
    fi
    echo "$tested"
    # adrenotools can end up on the phone's own driver without reporting an error: compare what answered
    stock="$("$SERVER" --check-driver system 2>/dev/null)"
    if [ -n "$tested" ] && [ "$tested" = "$stock" ]; then
        echo "warning: this looks exactly like the phone's own driver, so your driver may not actually be in use."
    fi

    rm -rf "${DRIVERS:?}/$name" && mv "$STAGED" "$DRIVERS/$name" || die "cannot install into $DRIVERS"
    STAGED=""
    save driver "$name"
    echo "Vortek now uses '$name'. Start your app again."
    echo "To go back: vortek-conf --system"
    warn_env VORTEK_DRIVER
}

remove_driver() {
    local name="$1"
    case "$name" in ""|.|..|*/*) die "give the name of an installed driver (see vortek-conf --list)" ;; esac
    [ -d "$DRIVERS/$name" ] || die "no installed driver called '$name'"
    rm -rf "${DRIVERS:?}/$name" || die "cannot delete it"
    echo "Removed '$name'."
    [ "$(value driver system)" = "$name" ] && use_system
    return 0
}

run_app() {
    local here num x_socket server_pid="" flags="--require-display"
    here="$(cd "$(dirname "$0")" && pwd)"
    export PATH="$PREFIX/bin:$PATH"
    if [ -f "$here/vortek-env.sh" ]; then . "$here/vortek-env.sh"; else . "$PREFIX/share/vortek/vortek-env.sh"; fi

    num="${DISPLAY#:}"; num="${num%%.*}"
    x_socket="${TMPDIR:-$PREFIX/tmp}/.X11-unix/X${num}"
    # VORTEK_SKIP_X11=1: you start Termux:X11 yourself. VORTEK_X11_ARGS e.g. "-force-bgra" or "-legacy-drawing".
    if [ -z "${VORTEK_SKIP_X11:-}" ] && ! pgrep -x termux-x11 >/dev/null 2>&1; then
        termux-x11 "$DISPLAY" ${VORTEK_X11_ARGS:-} >/dev/null 2>&1 &
    fi
    for _ in $(seq 1 100); do [ -S "$x_socket" ] && break; sleep 0.1; done
    if [ ! -S "$x_socket" ] && [ -z "${VORTEK_ALLOW_NO_DISPLAY:-}" ]; then
        die "no X display: $x_socket not found. Start Termux:X11 (termux-x11 $DISPLAY)."
    fi
    am start --user 0 -n com.termux.x11/com.termux.x11.MainActivity >/dev/null 2>&1 ||
        echo "note: open the Termux:X11 app manually to see the display."

    if [ ! -S "$VORTEK_SERVER_PATH" ] || ! pgrep -x vortek-server >/dev/null 2>&1; then
        [ -n "${VORTEK_ALLOW_NO_DISPLAY:-}" ] && flags=""
        vortek-server --socket "$VORTEK_SERVER_PATH" $flags ${VORTEK_SERVER_ARGS:-} &
        server_pid=$!
        for _ in $(seq 1 30); do [ -S "$VORTEK_SERVER_PATH" ] && break; sleep 0.1; done
    fi
    [ -S "$VORTEK_SERVER_PATH" ] || die "vortek-server did not start"
    [ -n "$server_pid" ] && trap 'kill '"$server_pid"' 2>/dev/null; cleanup' EXIT

    [ $# -gt 0 ] || set -- vkcube --wsi xlib
    "$@"
}

[ $# -gt 0 ] || { status; echo; echo "vortek-conf -h shows what you can change."; exit 0; }
while [ $# -gt 0 ]; do
    opt="$1"; shift
    case "$opt" in
        -h|--help) usage; exit 0 ;;
        -s|--status) status ;;
        --adrenotools)
            path=""
            if [ $# -gt 0 ] && [ "${1#--}" = "$1" ]; then path="$1"; shift; fi
            use_driver "$path" ;;
        --system) use_system ;;
        --list) list_drivers ;;
        --remove) [ $# -gt 0 ] || die "--remove needs a driver name"; remove_driver "$1"; shift ;;
        --device)
            [ $# -gt 0 ] || die "--device needs a name, a number or 'auto'"
            save device "$1"; echo "Device: $1"; shift ;;
        --software)
            case "${1:-}" in on|off) save allow-software "$1"; echo "Software renderers: $1"; shift ;; *) die "--software takes on or off" ;; esac ;;
        --bcn)
            case "${1:-}" in auto|off) save bcn "$1"; echo "BCn patch: $1"; warn_env VORTEK_BCN; shift ;; *) die "--bcn takes auto or off" ;; esac ;;
        --stop) stop_server; echo "Server stopped." ;;
        --run) run_app "$@"; exit $? ;;
        *) die "unknown option '$opt' (see vortek-conf -h)" ;;
    esac
done
