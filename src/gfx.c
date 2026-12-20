#include "gfx.h"
#include "police.h"
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <stdlib.h>

int gfx_w, gfx_h, mouse_x = -1, mouse_y = -1;
static Display *dpy;
static Window win;
static GC gc;
static Atom wm_delete;
static XImage *img;
static uint32_t *fb;
static Rect clip;

static void resize(int w, int h) {
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    if (img) XDestroyImage(img);              /* libere aussi fb */
    gfx_w = w; gfx_h = h;
    fb = calloc((size_t)w * h, 4);
    img = XCreateImage(dpy, DefaultVisual(dpy, DefaultScreen(dpy)), DefaultDepth(dpy, DefaultScreen(dpy)),
                       ZPixmap, 0, (char *)fb, w, h, 32, 0);
    if (!fb || !img) abort();
    gfx_noclip();
}

int gfx_open(const char *title, int w, int h) {
    dpy = XOpenDisplay(NULL);
    if (!dpy) return -1;
    int s = DefaultScreen(dpy);
    if (DefaultDepth(dpy, s) < 24) return -1;
    if (w > DisplayWidth(dpy, s)) w = DisplayWidth(dpy, s);
    if (h > DisplayHeight(dpy, s) - 60) h = DisplayHeight(dpy, s) - 60;
    win = XCreateSimpleWindow(dpy, RootWindow(dpy, s), 0, 0, w, h, 0, 0, 0x14171c);
    XStoreName(dpy, win, title);
    XSizeHints sh = {.flags = PMinSize, .min_width = 860, .min_height = 480};
    XSetWMNormalHints(dpy, win, &sh);
    XSelectInput(dpy, win, ExposureMask | KeyPressMask | ButtonPressMask | PointerMotionMask
                           | LeaveWindowMask | StructureNotifyMask);
    wm_delete = XInternAtom(dpy, "WM_DELETE_WINDOW", False);
    XSetWMProtocols(dpy, win, &wm_delete, 1);
    gc = XCreateGC(dpy, win, 0, NULL);
    XMapWindow(dpy, win);
    resize(w, h);
    return 0;
}
void gfx_close(void) { if (img) XDestroyImage(img); XCloseDisplay(dpy); }

int gfx_poll(Input *in) {
    while (XPending(dpy)) {
        XEvent e;
        XNextEvent(dpy, &e);
        *in = (Input){0};
        switch (e.type) {
        case ClientMessage:
            if ((Atom)e.xclient.data.l[0] == wm_delete) { in->type = IN_QUIT; return 1; }
            break;
        case ConfigureNotify:
            if (e.xconfigure.width != gfx_w || e.xconfigure.height != gfx_h)
                resize(e.xconfigure.width, e.xconfigure.height);
            in->type = IN_REDRAW; return 1;
        case Expose: in->type = IN_REDRAW; return 1;
        case LeaveNotify: mouse_x = mouse_y = -1; in->type = IN_REDRAW; return 1;
        case MotionNotify: mouse_x = e.xmotion.x; mouse_y = e.xmotion.y; in->type = IN_REDRAW; return 1;
        case KeyPress: {
            char b[8]; KeySym k = 0;
            XLookupString(&e.xkey, b, sizeof b, &k, NULL);
            in->type = IN_KEY; in->key = (int)k; return 1; }
        case ButtonPress:
            in->x = mouse_x = e.xbutton.x; in->y = mouse_y = e.xbutton.y;
            if (e.xbutton.button == 1) { in->type = IN_CLICK; return 1; }
            if (e.xbutton.button == 4 || e.xbutton.button == 5) {
                in->type = IN_WHEEL; in->delta = e.xbutton.button == 4 ? -1 : 1; return 1;
            }
        }
    }
    return 0;
}

void gfx_present(void) {
    XPutImage(dpy, win, gc, img, 0, 0, 0, 0, gfx_w, gfx_h);
    XSync(dpy, False);
}

void gfx_noclip(void) { clip = (Rect){0, 0, gfx_w, gfx_h}; }
void gfx_clip(Rect r) {
    int x1 = r.x + r.w, y1 = r.y + r.h;
    if (r.x < 0) r.x = 0;
    if (r.y < 0) r.y = 0;
    if (x1 > gfx_w) x1 = gfx_w;
    if (y1 > gfx_h) y1 = gfx_h;
    clip = (Rect){r.x, r.y, x1 - r.x, y1 - r.y};
}
int inside(Rect r, int x, int y) { return x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h; }

Color mix(Color a, Color b, float t) {
    if (t <= 0) return a;
    if (t >= 1) return b;
    int k = (int)(t * 256), r = 0;
    for (int s = 0; s < 24; s += 8) {
        int x = a >> s & 255, y = b >> s & 255;
        r |= (x + ((y - x) * k >> 8)) << s;
    }
    return (Color)r;
}

void fill(int x, int y, int w, int h, Color c) {
    int x1 = x + w, y1 = y + h;
    if (x < clip.x) x = clip.x;
    if (y < clip.y) y = clip.y;
    if (x1 > clip.x + clip.w) x1 = clip.x + clip.w;
    if (y1 > clip.y + clip.h) y1 = clip.y + clip.h;
    for (; y < y1; y++)
        for (int i = x; i < x1; i++) fb[(size_t)y * gfx_w + i] = c;
}
void frame(int x, int y, int w, int h, Color c) {
    fill(x, y, w, 1, c); fill(x, y + h - 1, w, 1, c);
    fill(x, y, 1, h, c); fill(x + w - 1, y, 1, h, c);
}

static int next_char(const char **s) {                /* UTF-8 -> Latin-1 */
    const unsigned char *p = (const unsigned char *)*s;
    int c = *p++;
    if (c >= 0xC0) {
        int n = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : 1;
        c &= 0x3F >> n;
        while (n-- && (*p & 0xC0) == 0x80) c = c << 6 | (*p++ & 0x3F);
    }
    *s = (const char *)p;
    return c == '\t' ? ' ' : c < 32 || c > 255 ? '?' : c;
}
int font_h(int f) { return polices[f].h; }
int text_w(int f, const char *s) { int n = 0; while (*s) { next_char(&s); n++; } return n * polices[f].w; }
int text(int x, int y, int f, Color c, const char *s) {
    int w = polices[f].w, h = polices[f].h, x0 = x;
    for (; *s; x += w) {
        const unsigned char *g = polices[f].px + (next_char(&s) - 32) * w * h;
        for (int j = 0; j < h; j++)
            for (int i = 0; i < w; i++, g++) {
                int px = x + i, py = y + j;
                if (!*g || px < clip.x || py < clip.y || px >= clip.x + clip.w || py >= clip.y + clip.h) continue;
                uint32_t *d = &fb[(size_t)py * gfx_w + px];
                *d = mix(*d, c, *g / 255.f);
            }
    }
    return x - x0;
}
