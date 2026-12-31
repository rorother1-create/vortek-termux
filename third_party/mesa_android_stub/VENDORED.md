# Mesa android_stub

Copied unmodified from official Mesa (`src/android_stub/` and the parts of `include/android_stub/` those four need),
main branch at commit 466b755 (27.0.0-devel, 2026-12-27), via the github.com/chaotic-cx/mesa-mirror mirror.
`backtrace_stub.cpp` is left out.

Licences: the stub sources are under Mesa's MIT licence (docs/license.rst in Mesa); the headers come from AOSP and
carry their own Apache-2.0 notices.

Mesa uses these only to link against and expects the real libraries at run time (`src/README.md`). Vortek installs them
in `$PREFIX/lib/vortek/`, which only the adrenotools linker namespace searches. There, a stub is used for a library
that is not already loaded, and its functions do nothing. They are installed only with `-Dandroid_stubs=true`: on an Adreno 710, `vortek-server --check-driver` with Turnip
segfaulted with them and passed without them.
