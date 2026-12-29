#ifndef VORTEK_SERVER_PLATFORM_H
#define VORTEK_SERVER_PLATFORM_H

/*
 * Platform layer of the Termux Vortek server.
 *
 * Termux:X11 is a regular X11 server, so the renderer is simply an X11 *client*: it asks
 * for the size of the window the Vulkan app created and draws finished frames into it.
 *
 * Xlib is kept out of this header on purpose (its macros clash with other code);
 * everything X11 lives in src/x11_window.c.
 */

#include <pthread.h>
#include <stdbool.h>

typedef struct WindowSystem {
    void* display;              /* Display*, opened lazily from $DISPLAY */
    pthread_mutex_t mutex;
    bool connectFailed;
} WindowSystem;

typedef struct X11Target X11Target;

extern void WindowSystem_init(WindowSystem* ws);
extern void WindowSystem_destroy(WindowSystem* ws);

/* True if the X display ($DISPLAY) can be opened. Tries to connect, so it can be used as a start-up probe. */
extern bool WindowSystem_isAvailable(WindowSystem* ws);

/* Window size in pixels, {0, 0} when the window does not exist (anymore). */
extern void WindowSystem_getSize(WindowSystem* ws, unsigned long window, short* outSize);

/* Size and depth from one query; `outDepth` may be NULL. */
extern void WindowSystem_getGeometry(WindowSystem* ws, unsigned long window, short* outSize, int* outDepth);

/* A drawing target bound to one window and one CPU-visible BGRA8 pixel buffer. */
extern X11Target* X11Target_create(WindowSystem* ws, unsigned long window, void* pixels, int width, int height);
extern bool X11Target_present(X11Target* target);
extern void X11Target_destroy(X11Target* target);

#endif
