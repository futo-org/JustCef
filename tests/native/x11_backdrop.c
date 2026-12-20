#include <X11/Xlib.h>
#include <stdio.h>

int main(void) {
    Display* display = XOpenDisplay(NULL);
    if (!display) return 2;
    const int screen = DefaultScreen(display);
    XSetWindowAttributes attributes = {0};
    attributes.override_redirect = True;
    attributes.background_pixel = 0xff00ff;
    attributes.event_mask = ButtonPressMask | ExposureMask;
    Window window = XCreateWindow(display, RootWindow(display, screen), 0, 0, DisplayWidth(display, screen), DisplayHeight(display, screen), 0,
                                  CopyFromParent, InputOutput, CopyFromParent, CWOverrideRedirect | CWBackPixel | CWEventMask, &attributes);
    XStoreName(display, window, "JustCef test backdrop");
    XMapWindow(display, window);
    XLowerWindow(display, window);
    XSync(display, False);
    printf("READY %lu\n", window);
    fflush(stdout);
    for (;;) {
        XEvent event;
        XNextEvent(display, &event);
        if (event.type == ButtonPress) {
            printf("CLICK %d %d\n", event.xbutton.x_root, event.xbutton.y_root);
            fflush(stdout);
        }
    }
}
