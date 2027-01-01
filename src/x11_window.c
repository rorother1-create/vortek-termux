#include <X11/Xlib.h>
#include <X11/Xlib-xcb.h>
#include <X11/Xutil.h>
#include <xcb/dri3.h>
#include <xcb/present.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "common.h"
#include "server_platform.h"
#include "ahb_compat.h"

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

/* ------------------------------------------------------------------ DRI3 + Present */

/* Termux:X11's private modifier: the "buffer" fd is a socket over which the AHardwareBuffer handle arrives. */
#define AHARDWAREBUFFER_SOCKET_FD 1255ull

struct X11Dri3 {
    xcb_connection_t* connection;
    xcb_window_t window;
    uint8_t depth;
    uint32_t eventId;
    xcb_special_event_t* events;
    xcb_pixmap_t pixmaps[X11_DRI3_BUFFERS];
    bool busy[X11_DRI3_BUFFERS];
    uint32_t serial;
    pthread_mutex_t mutex;   /* busy[] and the event queue: presents and acquires come from different threads */
};

static bool hasDri3AndPresent(xcb_connection_t* connection) {
    const xcb_query_extension_reply_t* dri3 = xcb_get_extension_data(connection, &xcb_dri3_id);
    const xcb_query_extension_reply_t* present = xcb_get_extension_data(connection, &xcb_present_id);
    if (!dri3 || !dri3->present || !present || !present->present) return false;

    /* the server rejects requests newer than the version the client asked for, so ask first */
    xcb_dri3_query_version_reply_t* dri3Version =
        xcb_dri3_query_version_reply(connection, xcb_dri3_query_version(connection, 1, 2), NULL);
    xcb_present_query_version_reply_t* presentVersion =
        xcb_present_query_version_reply(connection, xcb_present_query_version(connection, 1, 0), NULL);
    bool usable = dri3Version && presentVersion &&
                  (dri3Version->major_version > 1 || (dri3Version->major_version == 1 && dri3Version->minor_version >= 2));
    free(dri3Version);
    free(presentVersion);
    return usable;
}

X11Dri3* X11Dri3_create(WindowSystem* ws, unsigned long window) {
    pthread_mutex_lock(&ws->mutex);
    Display* display = getDisplay(ws);
    XWindowAttributes attributes;
    bool haveWindow = display && XGetWindowAttributes(display, (Window)window, &attributes);
    pthread_mutex_unlock(&ws->mutex);
    if (!haveWindow) return NULL;

    /* Xlib stays the owner of the connection; xcb itself is thread safe. */
    xcb_connection_t* connection = XGetXCBConnection(display);
    if (!hasDri3AndPresent(connection)) return NULL;

    X11Dri3* dri3 = calloc(1, sizeof(X11Dri3));
    if (!dri3) return NULL;
    pthread_mutex_init(&dri3->mutex, NULL);
    dri3->connection = connection;
    dri3->window = (xcb_window_t)window;
    dri3->depth = (uint8_t)attributes.depth;
    dri3->eventId = xcb_generate_id(connection);
    dri3->events = xcb_register_for_special_xge(connection, &xcb_present_id, dri3->eventId, NULL);

    xcb_generic_error_t* error = xcb_request_check(connection,
        xcb_present_select_input_checked(connection, dri3->eventId, dri3->window, XCB_PRESENT_EVENT_MASK_IDLE_NOTIFY));
    if (error || !dri3->events) {
        free(error);
        X11Dri3_destroy(dri3);
        return NULL;
    }
    return dri3;
}

bool X11Dri3_import(X11Dri3* dri3, int index, struct AHardwareBuffer* buffer, int width, int height, int strideInPixels) {
    int sockets[2];
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets) != 0) return false;

    /* The X server blocks reading the handle while it handles the request, so queue the handle first. */
    if (AHardwareBuffer_sendHandleToUnixSocket(buffer, sockets[0]) != 0) {
        close(sockets[0]);
        close(sockets[1]);
        return false;
    }

    xcb_pixmap_t pixmap = xcb_generate_id(dri3->connection);
    int32_t fds[1] = {sockets[1]};   /* xcb closes it after sending */
    xcb_generic_error_t* error = xcb_request_check(dri3->connection,
        xcb_dri3_pixmap_from_buffers_checked(dri3->connection, pixmap, dri3->window, 1, width, height,
            strideInPixels * 4, 0, 0, 0, 0, 0, 0, 0, dri3->depth, 32, AHARDWAREBUFFER_SOCKET_FD, fds));
    /* Only now: the server writes a byte to this socket before it reads the handle. */
    close(sockets[0]);

    if (error) {
        free(error);
        return false;
    }
    dri3->pixmaps[index] = pixmap;
    return true;
}

static void readIdleEvents(X11Dri3* dri3) {
    xcb_generic_event_t* event;
    while ((event = xcb_poll_for_special_event(dri3->connection, dri3->events))) {
        if (((xcb_present_generic_event_t*)event)->evtype == XCB_PRESENT_EVENT_IDLE_NOTIFY) {
            xcb_pixmap_t pixmap = ((xcb_present_idle_notify_event_t*)event)->pixmap;
            for (int i = 0; i < X11_DRI3_BUFFERS; i++) {
                if (dri3->pixmaps[i] == pixmap) dri3->busy[i] = false;
            }
        }
        free(event);
    }
}

bool X11Dri3_isIdle(X11Dri3* dri3, int index) {
    pthread_mutex_lock(&dri3->mutex);
    readIdleEvents(dri3);
    bool idle = !dri3->busy[index];
    pthread_mutex_unlock(&dri3->mutex);
    return idle;
}

bool X11Dri3_present(X11Dri3* dri3, int index, bool async) {
    pthread_mutex_lock(&dri3->mutex);
    dri3->busy[index] = true;
    xcb_present_pixmap(dri3->connection, dri3->window, dri3->pixmaps[index], ++dri3->serial,
                       0, 0, 0, 0,   /* whole pixmap, at the window origin */
                       0, 0, 0,      /* any CRTC; the GPU work is already finished, so no fences */
                       async ? XCB_PRESENT_OPTION_ASYNC : XCB_PRESENT_OPTION_NONE, 0, 0, 0, 0, NULL);
    bool sent = xcb_flush(dri3->connection) > 0;
    pthread_mutex_unlock(&dri3->mutex);
    return sent;
}

void X11Dri3_destroy(X11Dri3* dri3) {
    if (!dri3) return;

    for (int i = 0; i < X11_DRI3_BUFFERS; i++) {
        if (dri3->pixmaps[i]) xcb_free_pixmap(dri3->connection, dri3->pixmaps[i]);
    }
    /* checked and discarded: the window may be gone, which must not reach anyone's error handler */
    xcb_discard_reply(dri3->connection,
        xcb_present_select_input_checked(dri3->connection, dri3->eventId, dri3->window, XCB_PRESENT_EVENT_MASK_NO_EVENT).sequence);
    if (dri3->events) xcb_unregister_for_special_event(dri3->connection, dri3->events);
    xcb_flush(dri3->connection);
    pthread_mutex_destroy(&dri3->mutex);
    free(dri3);
}
