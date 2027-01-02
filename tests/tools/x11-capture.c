// An X11 test window that captures the mouse the way games do (this is what
// Godot does): hide the cursor, grab the pointer, and warp it to the middle
// after every move. It reads commands on stdin:
//
//   capture   capture the mouse
//   confine   only keep the pointer inside the window, like a strategy game
//   free      let it go
//
// It prints "moved X Y" with the sum of the raw movement it got while it had
// captured the mouse, "press N", and "focus in" and "focus out". Its cursor is a
// solid cyan square, so a screenshot shows whether its own cursor is on screen.
//
//   x11-capture TITLE [now] < commands     now: capture as soon as it opens
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/XInput2.h>
#include <stdio.h>
#include <string.h>
#include <sys/select.h>
#include <unistd.h>

static Display* d;
static Window   w;
static Cursor   shown, hidden;
static int      captured = 0, confined = 0, focused = 0, width = 600, height = 400;

static void grab(void) {
    XGrabPointer(d, w, True, ButtonPressMask | ButtonReleaseMask | PointerMotionMask, GrabModeAsync, GrabModeAsync, w, None, CurrentTime);
}

static void capture(void) {
    captured = 1;
    XDefineCursor(d, w, hidden);
    grab();
    XWarpPointer(d, None, w, 0, 0, 0, 0, width / 2, height / 2);
    XFlush(d);
}

static void release(void) {
    captured = confined = 0;
    XUngrabPointer(d, CurrentTime);
    XDefineCursor(d, w, shown);
    XFlush(d);
}

int main(int argc, char** argv) {
    d = XOpenDisplay(NULL);
    if (!d || argc < 2)
        return 1;
    setvbuf(stdout, NULL, _IOLBF, 0);
    const Window root = DefaultRootWindow(d);
    int          opcode, event, error;
    if (!XQueryExtension(d, "XInputExtension", &opcode, &event, &error))
        return 1;
    w = XCreateSimpleWindow(d, root, 0, 0, width, height, 0, 0, 0x5a2a08);
    XSelectInput(d, w, ButtonPressMask | ButtonReleaseMask | PointerMotionMask | FocusChangeMask | StructureNotifyMask);
    XStoreName(d, w, argv[1]);
    XClassHint hint = {argv[1], argv[1]};
    XSetClassHint(d, w, &hint);
    Atom del = XInternAtom(d, "WM_DELETE_WINDOW", False);
    XSetWMProtocols(d, w, &del, 1);

    char   empty[1] = {0};
    Pixmap map      = XCreateBitmapFromData(d, w, empty, 1, 1);
    XColor black    = {0};
    hidden          = XCreatePixmapCursor(d, map, map, &black, &black, 0, 0);

    Pixmap   shape = XCreatePixmap(d, w, 24, 24, 1);
    GC       gc    = XCreateGC(d, shape, 0, NULL);
    XSetForeground(d, gc, 1);
    XFillRectangle(d, shape, gc, 0, 0, 24, 24);
    XColor cyan = {.green = 65535, .blue = 65535};
    shown       = XCreatePixmapCursor(d, shape, shape, &cyan, &cyan, 12, 12);
    XDefineCursor(d, w, shown);

    unsigned char bits[XIMaskLen(XI_RawMotion)] = {0};
    XISetMask(bits, XI_RawMotion);
    XIEventMask mask = {XIAllMasterDevices, sizeof(bits), bits};
    XISelectEvents(d, root, &mask, 1);

    XMapWindow(d, w);
    double    sum[2] = {0, 0};
    int       now = argc > 2 && !strcmp(argv[2], "now"), input = 1, moved = 0;
    const int fd = ConnectionNumber(d);
    for (;;) {
        while (XPending(d)) {
            XEvent e;
            XNextEvent(d, &e);
            if (e.type == ClientMessage && (Atom)e.xclient.data.l[0] == del)
                return 0;
            if (e.type == MapNotify && now)
                capture();
            else if (e.type == ConfigureNotify) {
                width  = e.xconfigure.width;
                height = e.xconfigure.height;
            } else if (e.type == ButtonPress)
                printf("press %d\n", e.xbutton.button);
            else if ((e.type == FocusIn || e.type == FocusOut) && e.xfocus.detail != NotifyInferior && e.xfocus.mode != NotifyGrab && e.xfocus.mode != NotifyUngrab) {
                focused = e.type == FocusIn;
                printf("focus %s\n", focused ? "in" : "out");
                if ((captured || confined) && focused)
                    grab();
                else if (confined)
                    XUngrabPointer(d, CurrentTime);
            } else if (e.type == MotionNotify && captured && focused && moved) {
                moved = 0; // the warp makes such an event too
                XWarpPointer(d, None, w, 0, 0, 0, 0, width / 2, height / 2);
            } else if (e.type == GenericEvent && e.xcookie.extension == opcode && XGetEventData(d, &e.xcookie)) {
                const XIRawEvent* raw = e.xcookie.data;
                const double*     v   = raw->raw_values;
                // Half: during a grab the X server reports every move twice.
                if (captured && e.xcookie.evtype == XI_RawMotion) {
                    for (int i = 0; i < 2; i++) {
                        if (XIMaskIsSet(raw->valuators.mask, i))
                            sum[i] += *v++ / 2;
                    }
                    moved = 1;
                    printf("moved %.0f %.0f\n", sum[0], sum[1]);
                }
                XFreeEventData(d, &e.xcookie);
            }
        }
        XFlush(d);
        fd_set set;
        FD_ZERO(&set);
        FD_SET(fd, &set);
        if (input)
            FD_SET(0, &set);
        select(fd + 1, &set, NULL, NULL, NULL);
        if (input && FD_ISSET(0, &set)) {
            char          line[64] = "";
            const ssize_t n        = read(0, line, sizeof(line) - 1);
            input                  = n > 0;
            if (strstr(line, "capture"))
                capture();
            else if (strstr(line, "confine")) {
                confined = 1;
                grab();
            } else if (strstr(line, "free"))
                release();
        }
    }
}
