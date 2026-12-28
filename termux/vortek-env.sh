# Source me:  . termux/vortek-env.sh
PREFIX="${PREFIX:-/data/data/com.termux/files/usr}"
# Points the Vulkan loader at the Vortek ICD and the client at the server socket.
export VORTEK_SERVER_PATH="${VORTEK_SERVER_PATH:-${TMPDIR:-$PREFIX/tmp}/.vortek/V0}"
# the manifest is named after the CPU family (vortek_icd.aarch64.json, ...)
# (installed in $PREFIX/share/vulkan/icd.d, which the loader also searches by itself; setting VK_ICD_FILENAMES
# additionally restricts this app to the Vortek ICD)
for _icd in "$PREFIX"/share/vulkan/icd.d/vortek_icd.*.json "$PREFIX"/share/vortek/icd.d/vortek_icd.*.json; do
    [ -f "$_icd" ] && export VK_ICD_FILENAMES="$_icd" && break
done
unset _icd
[ -n "${VK_ICD_FILENAMES:-}" ] && export VK_DRIVER_FILES="$VK_ICD_FILENAMES"
export DISPLAY="${DISPLAY:-:0}"

# no software renderers next to the GPU (same filter as etc/profile.d/vortek-vulkan.sh)
if [ -z "${VORTEK_ALLOW_SOFTWARE:-}" ]; then
    case ",${VK_LOADER_DRIVERS_DISABLE:-}," in
        *",*lvp_icd*,"*) ;;
        *) export VK_LOADER_DRIVERS_DISABLE="${VK_LOADER_DRIVERS_DISABLE:+$VK_LOADER_DRIVERS_DISABLE,}*lvp_icd*,*swiftshader*" ;;
    esac
fi

# Force X11. The Vortek ICD only offers VK_KHR_surface + VK_KHR_xlib_surface and the display is Termux:X11, so apps must
# not pick Wayland (or XCB surfaces) on their own; Termux's vkcube, for instance, is built with all three and defaults to "auto".
# Set VORTEK_FORCE_X11=0 to leave the toolkit environment alone.
if [ "${VORTEK_FORCE_X11:-1}" != "0" ]; then
    unset WAYLAND_DISPLAY
    export XDG_SESSION_TYPE=x11
    export SDL_VIDEODRIVER=x11
    export GDK_BACKEND=x11
    export QT_QPA_PLATFORM=xcb          # Qt's name for its X11 platform plugin (its *windowing* is X11)
    export CLUTTER_BACKEND=x11
    export MOZ_ENABLE_WAYLAND=0
    export ELECTRON_OZONE_PLATFORM_HINT=x11
fi
