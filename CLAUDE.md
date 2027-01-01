# CLAUDE.md

Vortek for Termux: a Vulkan ICD plus a separate renderer process for Android (bionic).

**Why it exists:** Android GPU drivers (the system one, or adrenotools packages such as Turnip builds for Android) cannot be
loaded by Termux apps as normal drivers and have no X11 support. Vortek is the bridge: the app talks to our ICD, the
renderer runs the calls on the Android driver and draws each frame into Termux:X11. The driver never needs X11 support.

    app -> libvulkan_vortek.so --unix socket + shared-memory rings--> vortek-server -> Android Vulkan driver
                                                                          \-> host copy -> XPutImage -> Termux:X11

Mostly C (GNU11), vendored C++ (libadrenotools), Bash scripts, Meson. **Termux only**: do not add desktop-Linux or
Winlator paths back.

## Commands

On the device:

```sh
termux/build.sh                    # dependencies, build, install
vortek-conf -h                     # settings, custom drivers, launching
vortek-conf --run vkmark
vortek-conf --adrenotools <zip|folder|libvulkan_*.so>
```

By hand (Meson >= 0.60; Termux has **no** `meson` package, use `pip install meson`):

```sh
meson setup build                  # prefix defaults to /data/data/com.termux/files/usr
meson compile -C build && meson install -C build
meson test -C build                # handshake, device_selection, driver_package, driver_loader, e2e
termux/test/e2e.sh build           # end to end on its own
```

Options: `-Dbuild_renderer=false` (ICD only), `-Dadrenotools=disabled|enabled|auto`, `-Dicd_dir=...`.
Test programs are `build_by_default : false`.

## Map

| Area | Files (`src/`, headers in `include/`) |
|---|---|
| Client (ICD) | `client_main.c` (connect, auto-start, rings), `vulkan_calls.c`, `client_vk_object.c`, `vk_object_pool.c`, `descriptor_update_template.c`, `client_async_pipeline_manager.c` |
| Server core | `server_main.c` (options, accept loop, saved settings), `vk_context.c`, `request_handler.c` (dispatch), `server_vk_object.c`, `vulkan_helper.c` |
| Server features | `resource_memory.c`, `texture_decoder.c` (CPU BCn), `shader_inspector.c`, `server_async_pipeline_manager.c`, `synchronization_object_manager.c` |
| Presentation | `x11_window.c` (the only server file that includes Xlib/xcb), `ahb_present.c`, `xwindow_swapchain.c`, `wsi_extensions.c` (which window-system extensions apps see) |
| Driver choice | `vulkan_loader.c`, `driver_package.c`, `json_lite.c`, `adrenotools_bridge.c`, `bcn_support.c`, `device_selection.c` |
| Platform shims | `termux_shm.c` (memfd only, despite the `ashmem...` function name), `ahb_compat.c` (AHardwareBuffer via `dlopen`) |
| Shared | `arrays.c`, `ring_buffer.c`; `ring_buffer_pool.h` and `memory_pool.h` are header-only |

Also: `termux/` (scripts, tests, `termux-packages` draft recipe), `vortek_icd.json.in`, `export_symbols`.

`third_party/mesa_android_stub/` is Mesa's Android stubs (see its `VENDORED.md`); off by default (they crashed Turnip), else installed with the hooks into
`$PREFIX/lib/vortek/`, never into `$PREFIX/lib`.

**Do not edit** `third_party/libadrenotools/` (upstream plus the one change in `VENDORED.md`, BSD-2-Clause) or the vendored headers
(`include/vulkan/`, `include/vk_video/`, `include/ion/`, `include/spirv.h`), except that `vulkan.h`, `vulkan_xlib.h` and
`vulkan_xcb.h` are deliberately modified to need no X11/XCB headers.

## Protocol

- Socket: `$VORTEK_SERVER_PATH`, else `$TMPDIR/.vortek/V0`. The client sends `REQUEST_CODE_CREATE_CONTEXT` and gets
  10 fds back (server ring, client ring, 8 pool rings).
- Requests are `{int code, int size}` + payload in the server ring. Payloads of 4 MiB or more go over the socket
  after `REQUEST_CODE_SEND_EXTRA_DATA`.
- A new Vulkan call needs: a client function and dispatch entry, a request code, serializer functions, a server handler.
  Never renumber request codes.
- `include/vortek_serializer.h` has **no generator in this repo**: edit it by hand, carefully. `sizeof`/`serialize`
  take `const` pointers but temporarily patch the `pNext` chain through a `(void*)` cast, and `unserialize` writes
  through `const` members. Those casts are intentional.

## Rules that have bitten us

- Both halves compile with `__ANDROID__`. Server-only code is selected by `VORTEK_SERVER_BUILD`.
- There is no `/tmp`: use `$TMPDIR`. Paths under the prefix come from `VORTEK_PREFIX`.
- Never `dlopen("libvulkan.so")`: it resolves to Termux's Khronos loader, which loads Vortek again. Use
  `/system/lib64/libvulkan.so`.
- `vulkan-loader-generic` recommends a package that installs lavapipe. Install with `--no-install-recommends`.
- Termux has no `<spawn.h>`. Auto-start uses double fork + exec, with only async-signal-safe calls in between.
- Termux links with `lld`: every symbol named in `export_symbols` must exist (only the three ICD entry points).
- Qualcomm blob drivers have major version 512: use `driverVersion >> 22`, not `VK_API_VERSION_MAJOR`.
- The BCeNabler patch rewrites driver code: apply it at most once per process.
- adrenotools can fall back to the system driver silently; `vortek-server --check-driver` output shows what answered.
- The client runs inside arbitrary multi-threaded apps: no unguarded global init, no `exit()`.
- Scripts run with `set -u`: default every optional variable (`${VAR:-}`).
- Use `pgrep -x` / `pkill -x`; `-f` patterns can match the calling shell.

## Style

4 spaces, braces on the same line, follow the surrounding file. Comments explain why, not what. Vortek environment
variables start with `VORTEK_`. Keep API 24 bionic compatibility. The build should be **warning-free under Clang**:
fix causes, do not add `-Wno-` flags (GCC-only ones such as `-Wno-discarded-qualifiers` break this).

## Settings

Saved one per file in `$PREFIX/etc/vortek/`: `driver`, `device`, `bcn`, `allow-software`. Command-line flags win over
environment variables (`VORTEK_DRIVER`, `VORTEK_BCN`), which win over saved files. A running server keeps its
settings; stop it (`vortek-conf --stop`) to apply changes. Auto-started servers inherit the app's environment,
including `DISPLAY`.

Other variables: `VORTEK_DRIVER_PATH`, `VORTEK_HOOKS_DIR`, `VORTEK_SERVER_BIN`, `VORTEK_SERVER_ARGS`,
`VORTEK_NO_AUTOSTART`, `VORTEK_AUTOSTART_IDLE`, `VORTEK_AUTOSTART_TIMEOUT_MS`, `VORTEK_SKIP_X11`, `VORTEK_X11_ARGS`,
`VORTEK_ALLOW_NO_DISPLAY`, `VORTEK_FORCE_X11`, `VORTEK_ALLOW_SOFTWARE`, `VORTEK_X11_PRESENT`.

## Verifying changes

- Run `meson test -C build`. It uses a fake Vulkan driver (`termux/test/e2e/fakevk.c`, device list in
  `FAKEVK_DEVICES`, `;`-separated) and needs no GPU or X server.
- Presentation changes: `DISPLAY=:0 termux/test/x11_wsi.sh build` (real X server and Vulkan driver; on a PC, Xvfb +
  lavapipe). Do not advertise a window-system extension without its client entry points.
- A change to `meson.build`, a script or the recipe is not covered by those tests: build and run it.
- Real rendering, X11 presentation and custom-driver loading can only be checked on a phone. Say what was not run.

## Status and known limits

- Confirmed on a device by the owner: clean build, `vkmark` and `vulkaninfo` work. Not yet confirmed on a device:
  loading a custom adrenotools driver, the BCn patch, `vortek-conf`.
- Frames are copied through the CPU by default. `--x11-present dri3` / `VORTEK_X11_PRESENT=dri3` is a zero-copy path
  where the swapchain images are `AHardwareBuffer`s shown directly through DRI3 + Present (`ahb_present.c`); its
  Android part has not been run on a device.
- Only `B8G8R8A8` surfaces; the swapchain copy assumes `TRANSFER_SRC` layout without a barrier.
- A client disconnect does not destroy the Vulkan objects it created; restart the server to free them.
- `vortek-conf --software on` only changes what the server lists. The loader filter for lavapipe/SwiftShader stays
  unless `VORTEK_ALLOW_SOFTWARE=1` is set.

## Licensing and release

LGPL-2.1 (`LICENSE`), derived from Vortek; keep `NOTICE` current when adding derived code. `meson.build` declares
`LGPL-2.1-or-later`, which has not been checked against the upstream terms. The `termux-packages` recipe is a draft:
maintainer and checksum are placeholders, and it has passed only the linter.
