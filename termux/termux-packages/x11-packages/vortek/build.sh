# Draft recipe for https://github.com/termux/termux-packages (channel: x11-packages).
# Copy this directory to x11-packages/vortek/ in a termux-packages checkout, then:
#   ./build-package.sh -I vortek      (inside ./scripts/run-docker.sh when off-device)
#
# Checked with ./scripts/lint-packages.sh from termux-packages (see termux/README.md for the result).

TERMUX_PKG_HOMEPAGE=https://github.com/rorother1-create/vortek-termux
TERMUX_PKG_DESCRIPTION="Vortek Vulkan ICD and renderer server that runs Vulkan apps on the Android driver inside Termux:X11"
TERMUX_PKG_LICENSE="LGPL-2.1"
TERMUX_PKG_LICENSE_FILE="LICENSE"
TERMUX_PKG_MAINTAINER="@CHANGE-ME"
TERMUX_PKG_VERSION="1.0"
# Tag the repository v1.0 first (or switch to a git+https:// URL with TERMUX_PKG_GIT_BRANCH=main).
TERMUX_PKG_SRCURL=https://github.com/rorother1-create/vortek-termux/archive/refs/tags/v${TERMUX_PKG_VERSION}.tar.gz
TERMUX_PKG_SHA256=SKIP_CHECKSUM # replace with the real sha256 of the tag tarball before submitting

# The client ICD is loaded by the Khronos loader (vulkan-loader-generic provides the
# vulkan-loader-android name too); the server needs Xlib and xcb (DRI3, Present) at run time.
# libc++: the adrenotools parts are C++
TERMUX_PKG_DEPENDS="libc++, libx11, libxcb, unzip, vulkan-loader-generic"
# Vulkan headers are vendored (include/vulkan); xorgproto is for vortek-server's Xlib code.
TERMUX_PKG_BUILD_DEPENDS="xorgproto"

# The ICD manifest declares library_arch "64"; the code is aarch64-oriented.
TERMUX_PKG_EXCLUDED_ARCHES="arm, i686"

# build-package.sh detects meson.build and runs termux_step_configure_meson with --prefix=$TERMUX_PREFIX.
# The ICD manifest is installed to $TERMUX_PREFIX/share/vulkan/icd.d (the Meson default), where the
# vulkan-loader-generic loader finds it on its own.
TERMUX_PKG_EXTRA_CONFIGURE_ARGS="
-Dbuild_renderer=true
"
