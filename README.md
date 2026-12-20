<p align="center">
	<img src="logo.png" width="376" height="163" alt="Vortek Logo" />
</p>

# Vortek for Termux

Vortek lets Vulkan apps running in Termux use the Android GPU driver and show their output in
[Termux:X11](https://github.com/termux/termux-x11). It has two parts, built together from this folder:

- **`libvulkan_vortek.so`**: a Vulkan ICD that runs inside the app. It forwards Vulkan calls to the renderer over a unix
  socket and shared-memory ring buffers, and offers Xlib and XCB surfaces.
- **`vortek-server`**: the renderer. It runs those calls on the system Vulkan driver (format emulation, SPIR-V inspection,
  texture decoding, ...) and presents frames into the app's X11 window. The ICD starts it automatically on first use.

```
meson setup build          # defaults: Termux prefix /data/data/com.termux/files/usr
meson compile -C build && meson install -C build
```

See [termux/README.md](termux/README.md) for building, running, tests, environment variables and the current limits.
Attribution and license: [NOTICE](NOTICE), [LICENSE](LICENSE).
