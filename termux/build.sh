#!/data/data/com.termux/files/usr/bin/bash
# Build and install the Vortek client (libvulkan_vortek.so) and vortek-server inside Termux, with Meson.
set -euo pipefail
PREFIX="${PREFIX:-/data/data/com.termux/files/usr}"
cd "$(dirname "$0")/.."

pkg update -y
pkg install -y git clang ninja pkg-config procps python-pip x11-repo

# Termux has no `meson` package: it comes from pip (this is what worked on a real device).
command -v meson >/dev/null 2>&1 || pip install meson
# libx11 (+ libX11-xcb), libxcb (DRI3, Present) and xorgproto: only vortek-server needs them. The Vulkan headers are vendored in
# include/vulkan, so the vulkan-headers package is not needed to build.
pkg install -y libx11 libxcb xorgproto termux-x11-nightly

# The ICD manifest is only read by the Khronos loader (vulkan-loader-generic). The Android
# loader package (vulkan-loader-android) does not use ICD manifests; the two conflict, and
# generic also provides the android name, so installing generic is enough.
# --no-install-recommends: the loader *recommends* vulkan-icd, which installs the lavapipe/llvmpipe software driver,
# and apps may then pick it instead of the GPU.
pkg install -y --no-install-recommends vulkan-loader-generic vulkan-tools

rm -rf build
meson setup build --prefix="$PREFIX" --buildtype=release
meson compile -C build
meson install -C build
rm -f "$PREFIX/bin/vortek-x11" "$PREFIX/bin/vortek-adrenotools"   # replaced by vortek-conf

echo
echo "Installed:"
echo "  $PREFIX/lib/libvulkan_vortek.so                       (Vulkan ICD, client)"
echo "  $PREFIX/share/vulkan/icd.d/vortek_icd.aarch64.json    (ICD manifest)"
echo "  $PREFIX/bin/vortek-server                             (server daemon)"
echo "Next:  meson test -C build   then   vortek-conf --run"
echo "       (a Vulkan app that loads the Vortek ICD also starts vortek-server by itself when none is running)"
if ls "$PREFIX"/share/vulkan/icd.d/lvp_icd*.json >/dev/null 2>&1; then
    echo
    echo "note: the lavapipe software Vulkan driver is installed. New shells (and vortek-conf --run) hide it from apps;"
    echo "      to remove it completely:  pkg uninstall mesa-vulkan-icd-swrast"
fi
