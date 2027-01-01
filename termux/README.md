# Vortek on Termux / Termux:X11

Vortek has two halves:

- **client** (`libvulkan_vortek.so`): a Vulkan ICD that serializes calls over a unix socket + shared-memory rings.
- **server** (`vortek-server`, the "renderer"): runs those calls on the real GPU driver and shows the result.

Both live in **one folder and one Meson project**. What they share (ring buffers, serializer, protocol headers) sits next to
the client-only and server-only files, and file names say which side they belong to.

    meson.build, meson_options.txt, export_symbols, vortek_icd.json.in
    include/   all headers (+ vulkan/, vk_video/, ion/)
    src/       all sources:
                 client:  client_main.c  vulkan_calls.c  client_vk_object.c  vk_object_pool.c
                          descriptor_update_template.c  client_async_pipeline_manager.c
                 server:  server_main.c  vk_context.c  server_vk_object.c  request_handler.c  vulkan_helper.c
                          resource_memory.c  xwindow_swapchain.c  x11_window.c  texture_decoder.c  shader_inspector.c
                          server_async_pipeline_manager.c  synchronization_object_manager.c  termux_shm.c  ahb_compat.c
                 shared:  arrays.c  ring_buffer.c
    termux/          build + launch scripts, tests

Both halves run as ordinary Termux processes, with **Termux:X11** as the display.

    Vulkan app (X11 window) --> libvulkan_vortek.so --socket/rings--> vortek-server --> /system/lib64/libvulkan.so (GPU)
                                                                              |
                                                       frame copied to RAM -> XPutImage -> Termux:X11 window

## The `vortek-conf` command
One command for settings, custom drivers and launching apps; `vortek-conf -h` lists everything. For example:

    vortek-conf                                  # show the current settings
    vortek-conf --adrenotools /path/to/folder    # use a custom driver
    vortek-conf --run vkmark                     # start Termux:X11 + Vortek and run an app

Settings are saved in `$PREFIX/etc/vortek/`. It replaces the former `vortek-x11` / `vortek-adrenotools` commands.

## Build and run (on the device, inside Termux)

    termux/build.sh            # deps + meson build + install client, ICD manifest and vortek-server
    meson test -C build        # handshake + GPU-free client<->server end-to-end test
    vortek-conf --run        # Termux:X11 + server + `vkcube --wsi xlib` (vulkan-tools is installed by build.sh)

By hand:

    meson setup build --prefix=$PREFIX
    meson compile -C build && meson install -C build

Target and paths: **Termux on Android bionic**, install prefix `/data/data/com.termux/files/usr` (both are the Meson
defaults, so a plain `meson setup build` is enough). Installed files:

    $PREFIX/lib/libvulkan_vortek.so
    $PREFIX/share/vulkan/icd.d/vortek_icd.aarch64.json   (= /data/data/com.termux/files/usr/share/vulkan/icd.d/)
    $PREFIX/bin/vortek-server
    $PREFIX/bin/vortek-conf                                (launcher: Termux:X11 + server + app)
    $PREFIX/share/vortek/vortek-env.sh                    (sets VK_ICD_FILENAMES, VORTEK_SERVER_PATH, DISPLAY)
    runtime socket:        $TMPDIR/.vortek/V0     (= $PREFIX/tmp/.vortek/V0)
    texture cache (opt-in): $PREFIX/tmp/vortek

The prefix is passed to the code as `-DVORTEK_PREFIX`, so `--prefix=...` moves all of the above consistently.

Options (`meson_options.txt`): `-Dbuild_renderer=true|false` (default `true`; `false` builds only the ICD) and `-Dicd_dir=`.

Manual: `. termux/vortek-env.sh; vortek-server &; termux-x11 :0 & vkcube`.

`vortek-server --help` lists the options (Vulkan version, frame cap, present mode, resource-memory type,
device-extension filter, ...). Defaults: Vulkan version = what the driver reports (max 1.3), present mode immediate with no frame cap.

## Status — what is and isn't verified

| Piece | State |
|---|---|
| Meson files (`meson.build`) | **Not run** (no Meson in my sandbox). I compiled/linked/tested with the exact source lists, include order, defines and link flags they specify; `meson setup` itself is unverified |
| Client compiles (all files, incl. `vulkan_calls.c`) | Checked with Clang-16-style hard errors enabled (implicit declarations, int/pointer conversions) and *trap* system headers proving it uses only the vendored Vulkan headers |
| Server compiles (all files) | Same checks; `x11_window.c` additionally checked against Xlib-style macros (`Bool`, `Status`, `None`, `Success`, ...). Compiled with GCC only — Clang itself was not available |
| Client ⇄ server protocol | **Run end to end** on x86-64 Linux: real client library + real server, 10-ring handshake over `SCM_RIGHTS`, 50 round trips, reconnects, 2 concurrent clients, clean SIGTERM shutdown |
| `memory_pool.h`, ring buffers, handshake | Unit/mock tested (`termux/test/handshake_test.c`) |
| Build on a phone (Meson, Termux packages, bionic) | **Not run.** Expect small fixes on the first build |
| Real GPU rendering | **Not run.** Needs a device |
| X11 presentation (`src/x11_window.c`, `src/xwindow_swapchain.c`) | **Not run.** Compiled only against a stub `Xlib.h`; this is the newest code and the likeliest place for bugs |
| Auto-start of `vortek-server` by the client (first use, 6-way cold-start race → exactly 1 server, idle exit, `VORTEK_NO_AUTOSTART`, stale socket) | **Run** on x86-64 Linux in `termux/test/e2e.sh`; a negative control without the lock gave 6 servers. Not run on Android |
| Large (≥ 4 MiB) requests over the socket, extension/format queries, device creation | Not exercised (need a real driver) |

## How it works
**Client** (`libvulkan_vortek.so`: `src/client_*.c`, `vulkan_calls.c`, `vk_object_pool.c`, `descriptor_update_template.c`)
- Serializes every Vulkan call into the server ring buffer and reads results from the client ring or a pool ring.
- Surfaces are created client-side and only record the X window id (Xlib and XCB share it).
- Starts the server on first use (see *Auto-start*); initialization is thread-safe and retries once if it connected to a
  server that was just shutting down.
- Exports exactly the three ICD entry points listed in `export_symbols` (also what `lld` requires of a version script).

**Server** (`vortek-server`: `src/server_*.c`, `vk_context.c`, `request_handler.c`, `vulkan_helper.c`, `resource_memory.c`, ...)
- `server_main.c`: unix-socket accept loop, one context thread per client, command-line options, single-instance lock,
  idle exit, X display probe. Signals use `sigaction` without `SA_RESTART`, so `accept`/`poll` return on Ctrl-C and SIGTERM.
- `request_handler.c` and friends execute the calls on `/system/lib64/libvulkan.so` (opened by absolute path on purpose: a
  bare `libvulkan.so` would be Termux's own Khronos loader and loop back into Vortek's ICD).
- `x11_window.c`, `xwindow_swapchain.c`: each presented image is copied by the GPU into a host-visible buffer (cached
  memory preferred) and uploaded with `XPutImage`. Only `B8G8R8A8` surface formats are advertised so no CPU swizzle is
  needed. The per-image fence is reset before every reuse.
- `termux_shm.c`: `memfd` shared memory (no `/dev/ashmem`). `ahb_compat.c`: `AHardwareBuffer` functions resolved with
  `dlopen` (needed only by the fallback resource-memory path).
- Vulkan headers are vendored in `include/vulkan` (the version the serializer was generated against); `vulkan_xlib.h` and
  `vulkan_xcb.h` there declare the few X types themselves, so no X11 headers are needed outside `x11_window.c`.

## Known limits
- The fallback and `--x11-present copy` path is a CPU round trip (GPU → RAM → X socket). MIT-SHM exists in Termux:X11
  (see below) but would not remove the copy for us, because our frames sit in Vulkan-mapped memory that cannot be placed
  in a SysV segment. The default DRI3 path (see below) avoids the round trip.
- A client disconnect tears down its context but does not destroy the Vulkan objects it created; restart `vortek-server` if you churn many clients.
- Swapchain images are copied assuming `TRANSFER_SRC` layout, without an explicit layout barrier.
- `RGBA8` surface formats are not offered.

## Protocol notes (for anyone writing another server)
- Client connects to the socket and sends `{int REQUEST_CODE_CREATE_CONTEXT (=1), int 0}`.
- Server answers with **10 fds** via `SCM_RIGHTS`: server ring, client ring, 8 pool rings
  (4 MiB, 256 KiB, 8 × 128 B; each region is `size + 24` bytes: 5 × u32 header, data at offset 24).
- Requests go client → server ring as `{int code, int size}` + payload; replies come back on the client ring
  or a pool ring. Payloads ≥ 4 MiB are sent on the socket after a `PACK16(REQUEST_CODE_SEND_EXTRA_DATA, id)` header.
- Semaphores are futexes in the shared header words.

## Tests
    meson test -C build               # handshake (client + mock server) and e2e (client + real server, fake libvulkan)
    termux/test/e2e.sh build          # the e2e test on its own

## Bionic-specific notes
- No glibc-only APIs are used (audited includes/calls); `<threads.h>` replaced, `memfd_create` goes through `syscall()`,
  `AHardwareBuffer` is `dlopen`ed, thread ids come from `syscall(SYS_gettid)`.
- `linux/dma-heap.h` is optional: a byte-compatible fallback definition is used if the NDK sysroot lacks it.
- Tests and sockets use `$TMPDIR` (Termux has no `/tmp`).

## Vulkan loader: use `vulkan-loader-generic`
Termux has two loader packages that conflict with each other. `vulkan-loader-android` is the NDK's Android loader; it
discovers drivers through the Android HAL, not through ICD manifest files. `vulkan-loader-generic` is the Khronos loader,
which reads `vortek_icd.*.json` (via `VK_ICD_FILENAMES` or its search path), and it also *provides* the
`vulkan-loader-android` name. `termux/build.sh` therefore installs `vulkan-loader-generic`.

`vortek-server` must reach the *Android* driver, so it opens `/system/lib64/libvulkan.so` by absolute path. It never
falls back to a bare `libvulkan.so`: with the generic loader installed that name resolves to `$PREFIX/lib/libvulkan.so`,
which would enumerate Vortek's own ICD and loop back into the server.

## Packaging for termux-packages
Termux builds every package by cross-compiling with a standalone NDK toolchain (API level 24 by default) against the fixed
prefix `/data/data/com.termux/files/usr`, and auto-detects `meson.build`. A draft recipe is in
`termux/termux-packages/x11-packages/vortek/build.sh` (passes `lint-packages.sh`; never built inside termux-packages). Things it relies on:
- the tree builds under Meson cross-compilation (no target binaries are run at build time; tests only run on demand);
- the `AHardwareBuffer` functions are `dlopen`ed, so the API-24 sysroot headers are enough;
- the ICD manifest goes to `$PREFIX/share/vulkan/icd.d` (Meson default, overridable with `-Dicd_dir=`), where the loader finds it on its own.

## Headers: why nothing from the system is used
`include/vulkan` holds the Vulkan headers (version 302) the serializer was generated against; both the client and
the server use them, so a newer `vulkan-headers` package in Termux cannot break the build. The vendored `vulkan_xlib.h`
declares `Display`/`VisualID`/`Window` itself instead of including `<X11/Xlib.h>`, so the client needs no X11 headers and
Xlib's macros (`Status`, `Bool`, `None`, `Success`, ...) never leak into Vulkan code. `vulkan_calls.c` no longer includes `vk_icd.h`/`vk_layer.h` (it never used them), so no system Vulkan header can be
pulled in by accident. The vendored directories are plain `-I` paths, and compilers always search `-I` before the `-isystem
$PREFIX/include` that termux-packages injects. Only `vortek-server`
(`x11_window.c`) includes Xlib, so only it needs `libx11` and `xorgproto`.

## Checked against the real termux-packages sources
These were read from a local copy of the termux-packages repository, not from memory:
- **Linter:** `scripts/lint-packages.sh x11-packages/vortek/build.sh` passes (layout, name, license, URL, checksum field).
  That run caught a wrong variable name in my first draft: it is `TERMUX_PKG_EXCLUDED_ARCHES`.
- **Build-system detection:** `termux_step_configure` tries `*.cabal`, then a `configure` script, then `CMakeLists.txt`, and
  only then `meson.build`. This tree has no `CMakeLists.txt` on purpose; keeping one would route the build to CMake.
- **Meson invocation:** `termux_step_configure_meson` runs Meson (pinned 1.11.0) with a generated cross file and
  `--prefix $TERMUX_PREFIX --libdir lib --buildtype release --strip`, then our `TERMUX_PKG_EXTRA_CONFIGURE_ARGS`. The cross
  file sets `needs_exe_wrapper = true`, `cpu_family = aarch64` (our manifest is named from it) and `system = android`.
  Nothing in `meson.build` runs a target binary at configure time, and the test programs use `build_by_default : false`.
- **Flags:** `-Oz -fstack-protector-strong`; link with `-Wl,--enable-new-dtags,--as-needed,-z,relro,-z,now` (+ rpath when
  cross-compiling). I built and ran the tests with equivalent flags (GCC stand-ins, PIE server) and confirmed RELRO,
  `BIND_NOW` and RUNPATH in the output.
- **lld:** Termux links with lld, which errors when a version script names a symbol the library lacks (see Mesa's
  `0011-lld-undefined-version.diff`). `export_symbols` lists exactly the three ICD entry points and all are defined.
- **Loader:** `vulkan-loader-generic` conflicts with and provides `vulkan-loader-android`; the NDK loader package installs the
  system `libvulkan.so` at `$PREFIX/lib/libvulkan.so` (and links `/system/lib64/libvulkan.so` to it), the generic one installs
  the Khronos loader at that same path. Mesa's ICD subpackages depend on `vulkan-loader-generic`, as our recipe does.
- **`memfd_create`:** Mesa carries `0019-enforce-memfd-create-syscall.patch` because bionic at API 24 has no wrapper; `termux_shm.c`
  already calls the syscall directly.
- **Header versions:** Termux's `vulkan-headers` is 1.4.371 while the serializer was generated against 302, and the NDK's own
  Vulkan headers are deleted from the sysroot. Vendoring (above) is what keeps the build independent of both.

## Checked against the Termux:X11 source
Read from a local copy of `termux/termux-x11`:
- **Process name:** the server always runs as a process named `termux-x11` (loader mode and the `app_process --nice-name` fallback
  both use it), so `vortek-conf --run` checks with `pgrep -x termux-x11`. Start it with `termux-x11 :0 &`; the app is the activity
  `com.termux.x11/com.termux.x11.MainActivity`. The notification's *Exit* button does not stop the `termux-x11` command.
- **Socket:** `$TMPDIR/.X11-unix/X<n>`, `TMPDIR` defaulting to `/data/data/com.termux/files/usr/tmp`
  (`cmdentrypoint.cpp`). `vortek-conf --run` waits for exactly that file. If you use proot/chroot, `TMPDIR` must point at the
  container's `/tmp` (proot: `--shared-tmp`); the Termux README says so too.
- **Authentication:** the server has no X authority handling, so `vortek-server` connects as a plain local client.
- **Pixel format (verifies the BGRA design):** the root visual is depth 24 with masks `0xFF0000/0x00FF00/0x0000FF` at 32 bits per
  pixel, i.e. BGRX in memory, the same byte order as Vulkan `B8G8R8A8`. That is why only BGRA surface formats are offered and
  `XPutImage` needs no swizzle.
- **Display problems:** pass server flags through `VORTEK_X11_ARGS`: `-force-bgra` if colours are swapped, `-legacy-drawing` if the
  screen is black. Install the `sharedUid` APK variant if Android throttles Termux while Termux:X11 is in front (needs the
  GitHub build of Termux).

### What the server offers for faster presentation (not implemented here)
- **MIT-SHM** is built in, through `libandroid-shmem` (an ashmem emulation of SysV shm). Clients need that library
  (`pkg install libandroid-shmem`; Mesa links it). `-force-sysvshm` switches to real SysV syscalls.
- **DRI3 v2 + Present** are built in (`-disable-dri3` turns them off). `pixmap_from_fds` accepts:
  - `DRM_FORMAT_MOD_LINEAR` / invalid / `1274` (raw mmappable fd): the server mmaps the fd as BGRA8, a CPU-visible copy path;
  - `1255` / `1256` (flipped) / `1257` (RGBA): an `AHardwareBuffer` handle passed over a unix socket, formats
    `R8G8B8X8`, `R8G8B8A8` or `B8G8R8A8` only: the zero-copy GPU path.

### Zero-copy presentation (the default)
`--x11-present copy`, or `VORTEK_X11_PRESENT=copy` for auto-started servers (stop a running server first), selects the
older `XPutImage` path instead.
This follows the X11 WSI of pipetto-crypto's Mesa wrapper: the swapchain images are themselves BGRA
`AHardwareBuffer`s that Termux:X11 holds as DRI3 pixmaps (modifier 1255), so the app renders straight into what is
shown. A thread per swapchain waits for the GPU and sends the Present request (`src/ahb_present.c`), and an image is
reused once the X server reports it idle. Termux:X11 flips a full-screen window's buffer; for smaller windows it still
copies on its side, with the CPU.

It falls back to `XPutImage` if the X server has no DRI3 1.2 (e.g. `termux-x11 -disable-dri3`), Android is older than
8.0 or the driver cannot use the buffers. `server.log` or the server's terminal says which path is in use. Add
`--max-fps 60` to limit the frame rate (there is no limit by default).

**The Android part has not been run on a device.** The threading, idle tracking and frame cap were tested on a PC with
ordinary memory and pixmaps standing in for `AHardwareBuffer` and DRI3.

## X11 is forced
Vortek's only window systems are Xlib and XCB, and the display is Termux:X11, so apps must not choose another window system on their own. Termux's own `vkcube` is
built with Wayland, XCB and Xlib support and defaults to `--wsi auto`, which can pick one Vortek does not offer.
`vortek-env.sh` (sourced by `vortek-conf --run` / `vortek-conf --run`) therefore:
- unsets `WAYLAND_DISPLAY` and sets `XDG_SESSION_TYPE=x11`;
- sets `SDL_VIDEODRIVER=x11`, `GDK_BACKEND=x11`, `QT_QPA_PLATFORM=xcb` (Qt's name for its X11 plugin), `CLUTTER_BACKEND=x11`,
  `MOZ_ENABLE_WAYLAND=0`, `ELECTRON_OZONE_PLATFORM_HINT=x11`;
- makes the default demo `vkcube --wsi xlib`.

`VORTEK_FORCE_X11=0` turns the environment part off.

## Window systems and "no display"
Vulkan apps present into an X11 window, and both kinds of X11 Vulkan surface work: **Xlib** (`VK_KHR_xlib_surface`) and **XCB**
(`VK_KHR_xcb_surface`). Surface creation is client-side and only records the 32-bit X window id, which Xlib and XCB share, so
the server needs no XCB code. `include/vulkan/vulkan_xcb.h` declares the three xcb
types itself (like `vulkan_xlib.h`), so no xcb headers are needed to build.

Window-system extensions come from Vortek, not from the Android driver (`src/wsi_extensions.c`):

- instance: `VK_KHR_surface`, `VK_KHR_xlib_surface`, `VK_KHR_xcb_surface`, `VK_KHR_get_surface_capabilities2`;
- device: `VK_KHR_swapchain`.

The driver's other window-system extensions (swapchain maintenance and mutable format, incremental present, present
id/wait, HDR metadata, display timing, ...) are hidden because Vortek does not implement them. Other driver extensions
are passed through. Opaque windows offer `OPAQUE` and `INHERIT` composite alpha; 32-bit windows offer
`PRE_MULTIPLIED` and `INHERIT`.

Nothing can present without a display, so that is checked up front:
- `vortek-conf --run` / `vortek-conf --run` stop with an error if `$TMPDIR/.X11-unix/X<n>` does not appear (after starting Termux:X11);
  `VORTEK_ALLOW_NO_DISPLAY=1` overrides this.
- `vortek-server` probes `$DISPLAY` at start-up and logs whether it is reachable; `--require-display` (which the launcher
  passes) makes it exit with status 1 instead of running without one.
- If the display disappears later, `vkGetPhysicalDeviceSurfaceCapabilitiesKHR` returns `VK_ERROR_SURFACE_LOST_KHR` instead of
  a successful 0x0 surface (which would only fail later with a confusing swapchain error). This last change is reviewed and
  compiled but not run: exercising it needs a real driver.

## ICD location
The manifest is installed to `/data/data/com.termux/files/usr/share/vulkan/icd.d/vortek_icd.<arch>.json` (with the default
Termux prefix), a directory the Khronos loader (`vulkan-loader-generic`) searches by itself, so Vulkan apps can find Vortek
without any environment variables. `library_path` is the absolute `$PREFIX/lib/libvulkan_vortek.so`.

Because it is in the default search path, *every* Vulkan app will consider Vortek next to other installed ICDs (Mesa's
turnip, swrast, ...). With no `vortek-server` running the client fails cleanly: its entry points resolve to nothing instead of
crashing (tested), so the loader should skip it, but I have not run the real loader against that. To pin one app to Vortek
only, set `VK_ICD_FILENAMES` (that is what `vortek-env.sh` does); to keep Vortek out of the default search path, configure
with `-Dicd_dir=share/vortek/icd.d`.

## Auto-start: the ICD calls the renderer when it is used
Nobody has to start `vortek-server` by hand. The first time an app uses the Vortek ICD (`vortekInitOnce`) and nothing is
listening on the socket, the client starts the server itself, waits for the socket and connects:
- **Detached:** double fork + `setsid`, stdin from `/dev/null`, stdout/stderr to `<socket dir>/server.log`
  (`$TMPDIR/.vortek/server.log`), no inherited file descriptors, so the server outlives the app. (Termux's NDK has no
  `<spawn.h>`, and the client runs inside arbitrary multi-threaded apps, so only async-signal-safe calls run between `fork` and `exec`.)
- **One server only:** the server takes an exclusive lock on `<socket>.lock` before touching the socket. When several apps
  start at once on a cold system, the later servers print "already running" and exit.
- **Idle exit:** an auto-started server quits after 60 s without clients (`--idle-exit`), removing its socket. A client
  that connects while it is shutting down retries once.
- **Once per process:** a failed start is not retried on every call; startup is only tried when the socket is missing or
  refuses connections.

| Variable | Meaning |
|---|---|
| `VORTEK_NO_AUTOSTART=1` | never start the server |
| `VORTEK_SERVER_BIN` | server executable (default: `$PREFIX/bin/vortek-server`, then `$PATH`) |
| `VORTEK_SERVER_ARGS` | extra `vortek-server` options, e.g. `"--max-fps 60 --vk-version 1.1"` |
| `VORTEK_AUTOSTART_IDLE` | idle seconds before it exits, `0` = never (default 60) |
| `VORTEK_AUTOSTART_TIMEOUT_MS` | how long to wait for the socket (default 8000) |

Things to know:
- The server uses *its own* `DISPLAY` (it is an X11 client), inherited from the app that started it. Start your apps on the
  same Termux:X11 display, or run `vortek-conf --run` / `vortek-server --require-display` yourself first.
- Because the manifest is in the default ICD directory, every Vulkan app that loads all ICDs will also start Vortek's server.
  Set `VORTEK_NO_AUTOSTART=1` (or pin the app to another driver with `VK_ICD_FILENAMES`) if you do not want that.
- If the server fails to come up, the app waits up to the timeout and then Vortek simply is not available; the reason is in `server.log`.

## Which GPU and which driver
**Driver library.** By default the server uses the Android system GPU driver (`/system/lib64/libvulkan.so`).

**Devices shown to apps.** The system GPU is listed first. Software renderers (llvmpipe, lavapipe, SwiftShader, softpipe,
anything of type CPU) are hidden, unless there is no GPU at all. Server options (pass them to auto-started servers with
`VORTEK_SERVER_ARGS`): `--device adreno` or `--device 1` to pick one device, `--allow-software` to show software ones after the GPU.

**Software drivers from other packages.** Termux's `vulkan-loader-generic` *recommends* `vulkan-icd`, which installs lavapipe
(`mesa-vulkan-icd-swrast`); the loader then offers it to apps next to Vortek, and apps may pick it. `termux/build.sh` installs with
`--no-install-recommends`, and login shells (`etc/profile.d/vortek-vulkan.sh`) plus `vortek-conf --run` set
`VK_LOADER_DRIVERS_DISABLE=*lvp_icd*,*swiftshader*`. Real GPU drivers (for example Turnip) are not filtered.
`VORTEK_ALLOW_SOFTWARE=1` keeps the software ones. Shells that were already open need to be restarted.

## Custom GPU drivers (adrenotools format)
**Easiest way:** `vortek-conf --adrenotools /path/to/driver` (.zip, folder or `libvulkan_*.so`; without a path it asks).
It installs the driver, tests it and remembers it. `vortek-conf --system` goes back. The manual way is below.

A driver package is a folder with the driver library and a `meta.json`, e.g.:

    my-turnip/
        meta.json
        libvulkan_freedreno.so

    {"schemaVersion": 1, "name": "Turnip", "vendor": "Mesa", "driverVersion": "24.1",
     "minApi": 28, "libraryName": "libvulkan_freedreno.so"}

The library loaded is `libraryName` from `meta.json` (a plain file name). Without it, the first `libvulkan_*.so`, then `vulkan*.so`.

    mkdir -p $PREFIX/share/vortek/drivers && unzip my-turnip.zip -d $PREFIX/share/vortek/drivers/my-turnip
    VORTEK_DRIVER=my-turnip vortek-conf --run            # or: vortek-server --driver my-turnip, or --driver /path/to/folder

- Names are searched in `$VORTEK_DRIVER_PATH`, `$PREFIX/share/vortek/drivers`, `~/.local/share/vortek/drivers`.
- The folder must be in Termux's own storage (not `/sdcard`, which does not allow loading libraries) and must not be world-writable.
- If the driver cannot be used, the server says why and falls back to the system driver (`--driver-strict` fails instead).
- Needs arm64 and Android 9+, plus the hook libraries built with Vortek (`$PREFIX/lib/vortek/libmain_hook.so`, `libhook_impl.so`).
  That folder is searched before anything else when Android's libraries are loaded for the driver, so it must not be
  `$PREFIX/lib`: Termux's libraries there (`libandroid-stub`'s `libbinder_ndk.so`, for one) would replace the system's.
- `-Dandroid_stubs=true` also puts Mesa's Android stub libraries there (`third_party/mesa_android_stub`). **Off by
  default:** with them installed, Turnip crashed on an Adreno 710, and it worked once they were deleted.
- A running server keeps its driver: stop it (`pkill vortek-server`) after changing `VORTEK_DRIVER`.

## BCn textures
Most desktop games use BC1-7 ("BCn") textures, which many Adreno blob drivers do not report. At start-up the server applies
adrenotools' **BCeNabler** once: on a Qualcomm blob driver 512.x older than 512.514 it patches the loaded driver to support BCn
natively; newer blobs already do; other drivers are left alone. Whenever the driver (after that) lacks BCn, Vortek's CPU decoder
takes over automatically. The patch rewrites driver code: if apps crash, use `--bcn off` (or `VORTEK_BCN=off`).

## Not ported from bionic-vulkan-wrapper
GPU (compute shader) BC decoding, SPIR-V rewriting workarounds, depth-format overrides, and its zero-copy DRI3 present path.
