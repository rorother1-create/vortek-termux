# CLAUDE.md

## Project overview

Vortek for Termux is a Vulkan 1.3 ICD plus a separate renderer process for Android/Termux. The client serializes Vulkan calls through a Unix socket and shared-memory ring buffers; the server executes them against `/system/lib64/libvulkan.so` and presents frames in Termux:X11.

The repository is primarily C (GNU11), with a small amount of C++ for vendored libadrenotools, Bash launch/build scripts, and a Meson build. It targets Android bionic and is not a normal desktop Linux build.

## Repository map

- `meson.build`, `meson_options.txt`: the only build entry point.
- `include/`: shared and half-specific headers, vendored Vulkan/KHR/SPIR-V headers, and generated serializer declarations.
- `src/`: client, server, protocol, Vulkan object, ring-buffer, texture, X11, driver, and custom-driver implementation.
- `src/client_main.c`, `src/vulkan_calls.c`, `src/client_vk_object.c`: Vulkan ICD/client side.
- `src/server_main.c`, `src/vk_context.c`, `src/request_handler.c`: renderer process and per-client dispatch.
- `src/x11_window.c`, `src/xwindow_swapchain.c`: Termux:X11 presentation.
- `include/vortek_serializer.h`: generated large serializer table; change it only when the Vulkan API or generated protocol genuinely requires it.
- `include/request_codes.h`: numbered client/server request protocol.
- `termux/build.sh`: on-device dependencies, build, install, and package setup.
- `termux/vortek-conf.sh`: user-facing settings, custom driver, Termux:X11, and app launch command.
- `termux/vortek-env.sh`, `termux/vortek-profile.sh`: loader and X11 environment setup.
- `termux/test/`: host-independent and fake-driver tests plus the end-to-end smoke test.
- `third_party/libadrenotools/`: vendored upstream code; treat as vendored and do not modify unless the task explicitly requires it.
- `termux/termux-packages/x11-packages/vortek/build.sh`: draft termux-packages recipe.
- `vortek_icd.json.in`: Vulkan ICD manifest template.
- `export_symbols`: limits the shared library exports to the three loader entry points.
- `LICENSE`: LGPL-2.1 license text; `NOTICE`: attribution and derived-code summary.

### Source layout

- `src/client_main.c`: server socket discovery, auto-start, the initial context handshake, and ring ownership.
- `src/vulkan_calls.c`: client-side Vulkan call implementations and dispatch wrappers.
- `src/client_vk_object.c` / `src/server_vk_object.c`: side-specific Vulkan handle-to-object caches.
- `src/vk_object_pool.c`: client object-pool bookkeeping.
- `src/request_handler.c`: server dispatch table and implementations of Vulkan requests.
- `src/vk_context.c`: per-client ring/fd setup and extra-data request handling.
- `src/vulkan_helper.c`: instance/device setup, extension filtering/injection, feature/format checks, and driver BCn policy.
- `src/vulkan_loader.c` / `src/driver_package.c` / `src/json_lite.c`: system/custom driver loading and `meta.json` parsing.
- `src/device_selection.c`: GPU/software ranking and explicit device-name/index selection.
- `src/resource_memory.c` / `src/ahb_compat.c` / `src/termux_shm.c`: resource memory, AHardwareBuffer, memfd, and Ashmem compatibility.
- `src/ring_buffer.c` / `src/ring_buffer_pool.c` and `src/arrays.c`: transport, pool, and container primitives.
- `src/x11_window.c` / `src/xwindow_swapchain.c`: Xlib display/window and Vulkan-to-X presentation.
- `src/texture_decoder.c` / `include/bc_decoder.h`: CPU BCn decoding and format fallback.
- `src/shader_inspector.c` / `include/spirv.h`: SPIR-V parsing and shader compatibility inspection.
- `src/server_async_pipeline_manager.c` / `src/client_async_pipeline_manager.c`: asynchronous pipeline creation and synchronization.
- `src/synchronization_object_manager.c`: fence/semaphore wait thread management.
- `src/bcn_support.c` / `src/adrenotools_bridge.c`: BCeNabler policy and the libadrenotools C bridge.

Vendored or generated material must be treated differently from project code:

- `include/vulkan/**`, `include/vk_video/**`, `include/spirv.h`, and the ION headers are vendored/standards headers and should not be replaced by Termux or system headers.
- `include/vortek_serializer.h` and `include/request_codes.h` are protocol/API serialization material; keep numbering and serializer macros in lockstep.
- `third_party/libadrenotools/**` is copied unmodified upstream code, with separate BSD-2-Clause and linkernsbypass licensing.

## Build and test

The default Meson prefix is `/data/data/com.termux/files/usr`.

```sh
meson setup build
meson compile -C build
meson install -C build
meson test -C build
```

Useful build variants:

```sh
meson setup build-client -Dbuild_renderer=false
meson setup build-cross --cross-file <ndk-meson-cross-file> --prefix=/data/data/com.termux/files/usr
```

On Termux:

```sh
termux/build.sh
vortek-conf --run
vortek-conf --status
```

The test executables are intentionally excluded from normal builds with `build_by_default : false`. Available Meson tests cover:

- `handshake`: real client and mock server with shared-memory fd passing.
- `device_selection`: GPU/software ranking and explicit device selection.
- `driver_package`: JSON and custom-driver package handling.
- `driver_loader`: custom/system driver selection and BCn policy.
- `e2e`: real client/server binaries with a fake Vulkan library, including auto-start, cold-start races, stale sockets, and device filtering.

Supporting test sources:

- `termux/test/e2e/fakevk.c`: minimal fake Vulkan implementation for the renderer/e2e path.
- `termux/test/e2e/client_test.c`: client-only Vulkan/physical-device assertions.
- `termux/test/handshake_test.c`: mock server for ring fd and shared-memory handshake.
- `termux/test/device_selection_test.c`: ranking, software-device filtering, and explicit selection cases.
- `termux/test/driver_package_test.c`: JSON parser, package discovery, symlinks, permissions, and API-level cases.
- `termux/test/driver_loader_test.c`: system/custom driver loading and BCeNabler result-policy cases.

Run the end-to-end script directly after building:

```sh
termux/test/e2e.sh build
```

Tests that need a real Android GPU or X server are not included in the local suite.

## Architecture and protocol

- `libvulkan_vortek.so` is the only code loaded by the Vulkan app. It exports only `vk_icdGetInstanceProcAddr`, `vk_icdGetPhysicalDeviceProcAddr`, and `vk_icdNegotiateLoaderICDInterfaceVersion`.
- The client initializes one context over `VORTEK_SERVER_PATH` or `$TMPDIR/.vortek/V0`.
- Context creation sends `REQUEST_CODE_CREATE_CONTEXT` and receives 10 shared-memory fds: the server ring, client ring, and eight pool rings.
- Requests use a header of `{int code, int size}`. Large payloads go over the socket with `REQUEST_CODE_SEND_EXTRA_DATA`; ring payloads otherwise remain in shared memory.
- Ring layout and protocol constants live in `include/vortek.h`, `include/ring_buffer.h`, `include/ring_buffer_pool.h`, and `include/request_codes.h`.
- Preserve the client/server protocol direction and request-code numbering when changing calls. Adding a Vulkan call generally requires matching client serialization, a server handler, and request-code/serializer changes.
- The server creates a context thread per client and dispatches request codes in `src/request_handler.c`.
- Vulkan objects are tracked separately on the client and server; keep object lifetimes and handle mappings aligned.
- Shared-memory resources and semaphores are platform-sensitive. Android-specific fallbacks belong in the corresponding `*compat`, `termux_shm`, or `resource_memory` code.

## Development conventions

- Follow existing C style: GNU11, 4-space indentation, braces on the same line for definitions and control blocks, `CamelCase` for public-ish helpers/types and `internal*` or `static` names for private helpers.
- Use `/* */` for meaningful implementation comments and avoid restating obvious code.
- Keep client and server behavior split: files named `client_*` and `server_*` should not introduce cross-side assumptions.
- Shared code goes in `src/arrays.c`, `src/ring_buffer.c`, or appropriately named headers/sources; do not duplicate ring or memory-pool logic.
- Vulkan structures and enums come from `include/vulkan/`; do not depend on host Vulkan headers. Xlib types are only needed by `src/x11_window.c`; XCB declarations are vendored in `include/vulkan/vulkan_xcb.h`.
- Use `_GNU_SOURCE`/existing portability patterns for Android. Avoid glibc-only APIs, and preserve API-24 bionic compatibility.
- Prefix Vortek-specific environment variables with `VORTEK_`.
- Keep shell scripts compatible with `/data/data/com.termux/files/usr/bin/bash` and `set -u`/`set -euo pipefail` conventions already used.

When changing configuration or packaging:

- Update `meson.build`, `meson_options.txt`, the ICD template, and installed-script/env behavior together.
- Keep `termux/build.sh` and `termux/termux-packages/x11-packages/vortek/build.sh` aligned, but do not treat the package recipe as release-ready: its maintainer and source checksum are placeholders.
- Review `termux/vortek-conf.sh` before changing saved settings; it stores one value per `$PREFIX/etc/vortek/<name>` file and stops running servers after configuration changes.
- Review `termux/vortek-env.sh` and `termux/vortek-profile.sh` together when changing loader selection or software-driver filtering.

## Build and runtime settings

- Prefix-sensitive paths must flow through `VORTEK_PREFIX` and Meson `-Dprefix=...`; do not hard-code a second prefix.
- System driver: `/system/lib64/libvulkan.so`. Never replace this with a bare `libvulkan.so`, because a generic loader can resolve back to Vortek and create a loop.
- Custom packages are directories containing `meta.json` plus `libraryName`; package names are resolved through `VORTEK_DRIVER_PATH`, `$PREFIX/share/vortek/drivers`, and `~/.local/share/vortek/drivers`.
- Device selection hides software renderers by default. Preserve `--allow-software` and explicit `--device` behavior.
- `vortek-conf --run` forces X11-related environment variables unless `VORTEK_FORCE_X11=0`.
- Auto-start uses `VORTEK_NO_AUTOSTART`, `VORTEK_SERVER_BIN`, `VORTEK_SERVER_ARGS`, `VORTEK_AUTOSTART_IDLE`, and `VORTEK_AUTOSTART_TIMEOUT_MS`.
- A running server retains its device/driver settings; tests or launch changes may require stopping/restarting it.

## Licensing and vendored code

- Project code is LGPL-2.1-or-later; preserve copyright/license headers and update `NOTICE` when adding material derived from another project.
- `third_party/libadrenotools/` is vendored BSD-2-Clause code. It must be excluded from normal project warning/style changes and not copied or silently rewritten.
- The package recipe's maintainer and source checksum are placeholders; do not claim a release/package is complete until those are filled.

## Known limitations

- Presentation is CPU-mediated: GPU-to-host-memory copy followed by Xlib `XPutImage`.
- Swapchain assumptions include `TRANSFER_SRC` layout and `B8G8R8A8` surfaces.
- Client disconnect may leave Vulkan objects until the server context teardown/restart.
- A real phone, Android loader, and Termux:X11 display are required to verify real GPU rendering and X11 presentation.
