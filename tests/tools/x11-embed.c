// An X11 test app that shows another app inside its window, the way Godot shows
// the game you run from its editor: the inner window is one of its own, from
// another process, that this app keeps moving to the right spot. Like Godot it
// cuts the inner window off where there is no screen, and hides it when little is
// left. The outer window is dark, the inner one is red.
//
//   x11-embed TITLE X Y W H     where in the outer window the inner one goes
//
// The outer window's title is TITLE, the inner one's TITLE-inner. It prints
// "at X Y" when the outer window is told a new place, and "inner W H" with the
// size it gives the inner one, 0 0 when it hides it.
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/select.h>
#include <unistd.h>

static Display* d;

static Window make(const char* title, int width, int height, unsigned long color) {
    const Window w = XCreateSimpleWindow(d, DefaultRootWindow(d), 0, 0, width, height, 0, 0, color);
    XSelectInput(d, w, StructureNotifyMask);
    XStoreName(d, w, title);
    XClassHint hint = {(char*)title, (char*)title};
    XSetClassHint(d, w, &hint);
    const long pid = getpid();
    XChangeProperty(d, w, XInternAtom(d, "_NET_WM_PID", False), XA_CARDINAL, 32, PropModeReplace, (unsigned char*)&pid, 1);
    Atom del = XInternAtom(d, "WM_DELETE_WINDOW", False);
    XSetWMProtocols(d, w, &del, 1);
    return w;
}

static int gone(Display* display, XErrorEvent* e) {
    return 0;
}

static int inner(const char* title, int out) {
    prctl(PR_SET_PDEATHSIG, SIGTERM);
    if (!(d = XOpenDisplay(NULL)))
        return 1;
    const Window w = make(title, 400, 300, 0xff0000);
    XMapWindow(d, w);
    XFlush(d);
    int told = 0;
    for (;;) {
        XEvent e;
        XNextEvent(d, &e);
        if (e.type == MapNotify && !told)
            told = write(out, &w, sizeof(w)) > 0;
        if (e.type == ClientMessage && (Atom)e.xclient.data.l[0] == XInternAtom(d, "WM_DELETE_WINDOW", False))
            return 0;
    }
}

int main(int argc, char** argv) {
    int x, y, width, height, pipes[2];
    if (argc < 6 || sscanf(argv[2], "%d", &x) != 1 || sscanf(argv[3], "%d", &y) != 1 || sscanf(argv[4], "%d", &width) != 1 || sscanf(argv[5], "%d", &height) != 1 || pipe(pipes))
        return 1;
    char title[100];
    snprintf(title, sizeof(title), "%s-inner", argv[1]);
    setvbuf(stdout, NULL, _IOLBF, 0);

    if (!(d = XOpenDisplay(NULL)))
        return 1;
    XSetErrorHandler(gone);
    const Window w = make(argv[1], 1200, 800, 0x202020);
    XMapWindow(d, w);
    XFlush(d);
    sleep(1);
    if (!fork()) {
        close(ConnectionNumber(d));
        return inner(title, pipes[1]);
    }

    Window in      = 0;
    int    visible = 1, last[4] = {0}, at[2] = {-1, -1};
    for (;;) {
        fd_set         set;
        struct timeval often = {0, 50000};
        FD_ZERO(&set);
        FD_SET(pipes[0], &set);
        if (select(pipes[0] + 1, &set, NULL, NULL, &often) > 0 && !in && read(pipes[0], &in, sizeof(in)) > 0) {
            const Atom type = XInternAtom(d, "_NET_WM_WINDOW_TYPE_UTILITY", False);
            XSetTransientForHint(d, in, w);
            XChangeProperty(d, in, XInternAtom(d, "_NET_WM_WINDOW_TYPE", False), XA_ATOM, 32, PropModeReplace, (unsigned char*)&type, 1);
        }
        while (XPending(d)) {
            XEvent e;
            XNextEvent(d, &e);
            if (e.type == ClientMessage)
                return 0;
        }
        int    left, top;
        Window child;
        XTranslateCoordinates(d, w, DefaultRootWindow(d), 0, 0, &left, &top, &child);
        if (left != at[0] || top != at[1])
            printf("at %d %d\n", at[0] = left, at[1] = top);
        if (!in)
            continue;
        // Only what is on the X server's screens.
        XWindowAttributes root;
        XGetWindowAttributes(d, DefaultRootWindow(d), &root);
        int from[2] = {left + x, top + y}, to[2] = {left + x + width, top + y + height};
        for (int i = 0; i < 2; i++) {
            const int end = i ? root.height : root.width;
            from[i]       = from[i] < 0 ? 0 : from[i];
            to[i]         = to[i] > end ? end : to[i];
        }
        const int box[4] = {from[0], from[1], to[0] - from[0], to[1] - from[1]};
        const int show   = box[2] > 100 && box[3] > 100;
        if (show && memcmp(box, last, sizeof(box))) {
            XMoveResizeWindow(d, in, box[0], box[1], box[2], box[3]);
            memcpy(last, box, sizeof(box));
            printf("inner %d %d\n", box[2], box[3]);
        }
        if (show != visible) {
            if (show)
                XMapWindow(d, in);
            else {
                XUnmapWindow(d, in);
                printf("inner 0 0\n");
            }
            visible = show;
        }
        XFlush(d);
    }
}
