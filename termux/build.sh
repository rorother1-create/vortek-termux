#!/data/data/com.termux/files/usr/bin/bash
# Build and install the Vortek client (libvulkan_vortek.so) and vortek-server inside Termux, with Meson.
set -euo pipefail
PREFIX="${PREFIX:-/data/data/com.termux/files/usr}"
cd "$(dirname "$0")/.."

pkg update -y
pkg install -y git clang ninja pkg-config procps x11-repo python-pip

pip install meson
# libx11 + xorgproto: only vortek-server needs them (Xlib). The Vulkan headers are vendored in
# include/vulkan, so the vulkan-headers package is not needed to build.
pkg install -y libx11 xorgproto termux-x11-nightly

# The ICD manifest is only read by the Khronos loader (vulkan-loader-generic). The Android
# loader package (vulkan-loader-android) does not use ICD manifests; the two conflict, and
# generic also provides the android name, so installing generic is enough.
pkg install -y vulkan-loader-generic vulkan-tools

rm -rf build
meson setup build --prefix="$PREFIX" --buildtype=release
meson compile -C build
meson install -C build

echo
echo "Installed:"
echo "  $PREFIX/lib/libvulkan_vortek.so                       (Vulkan ICD, client)"
echo "  $PREFIX/share/vulkan/icd.d/vortek_icd.aarch64.json    (ICD manifest)"
echo "  $PREFIX/bin/vortek-server                             (server daemon)"
echo "Next:  meson test -C build   then   termux/start-x11.sh"
echo "       (a Vulkan app that loads the Vortek ICD also starts vortek-server by itself when none is running)"
