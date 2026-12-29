#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <stdlib.h>
#include <string.h>

#include "common.h"
#include "server_platform.h"

/*
 * X11 side of the Termux server: window size queries and frame upload.
 * Frames arrive as tightly packed BGRA8 pixels (VK_FORMAT_B8G8R8A8_*), which is
 * exactly what a 24/32-bit little-endian ZPixmap expects.
 */

struct X11Target {
    WindowSystem* ws;
    unsigned long window;
    GC gc;
    XImage* image;
    int width;
    int height;
};

static pthread_once_t xGlobalInitOnce = PTHREAD_ONCE_INIT;

static int ignoreXError(Display* display, XErrorEvent* event) {
    /* The app may destroy its window at any time (BadWindow/BadDrawable); never let Xlib abort the server. */
    (void)display;
    (void)event;
    return 0;
}

static void xGlobalInit(void) {
    XInitThreads();
    XSetErrorHandler(ignoreXError);
}

void WindowSystem_init(WindowSystem* ws) {
    memset(ws, 0, sizeof(WindowSystem));
    pthread_mutex_init(&ws->mutex, NULL);
}

void WindowSystem_destroy(WindowSystem* ws) {
    pthread_mutex_lock(&ws->mutex);
    if (ws->display) {
        XCloseDisplay((Display*)ws->display);
        ws->display = NULL;
    }
    pthread_mutex_unlock(&ws->mutex);
    pthread_mutex_destroy(&ws->mutex);
}

/* Caller must hold ws->mutex. */
static Display* getDisplay(WindowSystem* ws) {
    if (!ws->display && !ws->connectFailed) {
        pthread_once(&xGlobalInitOnce, xGlobalInit);
        ws->display = XOpenDisplay(NULL);
        if (!ws->display) {
            const char* name = getenv("DISPLAY");
            println("vortek: cannot open X display '%s' (is Termux:X11 running and DISPLAY set?)", name ? name : "");
            ws->connectFailed = true;
        }
    }
    return (Display*)ws->display;
}

bool WindowSystem_isAvailable(WindowSystem* ws) {
    pthread_mutex_lock(&ws->mutex);
    bool available = getDisplay(ws) != NULL;
    pthread_mutex_unlock(&ws->mutex);
    return available;
}

void WindowSystem_getSize(WindowSystem* ws, unsigned long window, short* outSize) {
    WindowSystem_getGeometry(ws, window, outSize, NULL);
}

void WindowSystem_getGeometry(WindowSystem* ws, unsigned long window, short* outSize, int* outDepth) {
    outSize[0] = 0;
    outSize[1] = 0;
    if (outDepth) *outDepth = 0;

    pthread_mutex_lock(&ws->mutex);
    Display* display = getDisplay(ws);
    if (display) {
        Window root;
        int x, y;
        unsigned int width, height, borderWidth, depth;
        if (XGetGeometry(display, (Drawable)window, &root, &x, &y, &width, &height, &borderWidth, &depth)) {
            outSize[0] = (short)width;
            outSize[1] = (short)height;
            if (outDepth) *outDepth = (int)depth;
        }
    }
    pthread_mutex_unlock(&ws->mutex);
}

X11Target* X11Target_create(WindowSystem* ws, unsigned long window, void* pixels, int width, int height) {
    X11Target* target = NULL;

    pthread_mutex_lock(&ws->mutex);
    Display* display = getDisplay(ws);
    XWindowAttributes attributes;
    if (display && XGetWindowAttributes(display, (Window)window, &attributes)) {
        target = calloc(1, sizeof(X11Target));
        target->ws = ws;
        target->window = window;
        target->width = width;
        target->height = height;
        target->gc = XCreateGC(display, (Drawable)window, 0, NULL);
        target->image = XCreateImage(display, attributes.visual, attributes.depth, ZPixmap, 0, (char*)pixels,
                                     width, height, 32, width * 4);
        if (!target->gc || !target->image) {
            if (target->gc) XFreeGC(display, target->gc);
            if (target->image) {
                target->image->data = NULL;   /* pixels belong to the caller */
                XDestroyImage(target->image);
            }
            free(target);
            target = NULL;
        }
    }
    pthread_mutex_unlock(&ws->mutex);
    return target;
}

bool X11Target_present(X11Target* target) {
    if (!target) return false;

    WindowSystem* ws = target->ws;
    pthread_mutex_lock(&ws->mutex);
    Display* display = (Display*)ws->display;
    if (display) {
        XPutImage(display, (Drawable)target->window, target->gc, target->image, 0, 0, 0, 0, target->width, target->height);
        XFlush(display);
    }
    pthread_mutex_unlock(&ws->mutex);
    return display != NULL;
}

void X11Target_destroy(X11Target* target) {
    if (!target) return;

    WindowSystem* ws = target->ws;
    pthread_mutex_lock(&ws->mutex);
    Display* display = (Display*)ws->display;
    if (display && target->gc) XFreeGC(display, target->gc);
    if (target->image) {
        target->image->data = NULL;   /* pixels belong to the swapchain */
        XDestroyImage(target->image);
    }
    pthread_mutex_unlock(&ws->mutex);
    free(target);
}
