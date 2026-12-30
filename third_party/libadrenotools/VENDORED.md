# libadrenotools (vendored)

Copied, with one change listed below, from the libadrenotools sources (Billy Laws, BSD-2-Clause; the linkernsbypass part has its own
LICENSE file) as shipped in the Winlator tree. Dev tools (`tools/`) and CMake files are left out; Vortek builds it from
the top-level `meson.build`.

Used for:
- `adrenotools_open_libvulkan`: loading a custom GPU driver package (see `termux/README.md`, "Custom GPU drivers").
- `adrenotools_get_bcn_type` / `adrenotools_patch_bcn`: the BCn enabler, which makes Adreno drivers report native BC1-7
  support (so the CPU BCn decoder is not needed).

arm64 only (`#error` on other architectures); needs Android's linker APIs (API 28+) at run time.

## Local change
`src/driver.cpp`: `tmpLibDir` is no longer discarded on Android 10+. Upstream loads the patched `libvulkan.so` from a
memfd there, which fails under Termux; Termux's own `libadrenotools` package patches the same spot
(`0001-avoid-memfd-when-tmpdir-set.patch`). Keep this when updating the copy.
