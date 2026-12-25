# Installed as $PREFIX/etc/profile.d/vortek-vulkan.sh.
#
# Keep software Vulkan drivers (lavapipe/llvmpipe, SwiftShader) from being offered to apps next to the GPU: Termux's
# vulkan-loader-generic recommends the vulkan-icd package, which installs lavapipe, and apps may then pick it.
# Only software drivers are filtered (loader variable VK_LOADER_DRIVERS_DISABLE, matched against the manifest file
# names); real GPU drivers stay. Set VORTEK_ALLOW_SOFTWARE=1 to keep them.
if [ -z "${VORTEK_ALLOW_SOFTWARE:-}" ]; then
    case ",${VK_LOADER_DRIVERS_DISABLE:-}," in
        *",*lvp_icd*,"*) ;;   # already added
        *) export VK_LOADER_DRIVERS_DISABLE="${VK_LOADER_DRIVERS_DISABLE:+$VK_LOADER_DRIVERS_DISABLE,}*lvp_icd*,*swiftshader*" ;;
    esac
fi
