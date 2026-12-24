#include <X11/Xlib.h>
#include <X11/X.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>

#define RR_Rotate_0 1
#define RRSetConfigSuccess 0
typedef unsigned short Rotation;
typedef unsigned short SizeID;
typedef unsigned long RROutput, RRCrtc, RRMode;
typedef struct { int width, height; int mwidth, mheight; } XRRScreenSize;
typedef struct XRRScreenConfiguration XRRScreenConfiguration;
typedef struct {
    RRMode id; unsigned int width, height; unsigned long dotClock;
    unsigned int hSyncStart, hSyncEnd, hTotal, hSkew;
    unsigned int vSyncStart, vSyncEnd, vTotal;
    char *name; unsigned int nameLength; unsigned long modeFlags;
} XRRModeInfo;
typedef struct {
    Time timestamp; Time configTimestamp;
    int ncrtc; RRCrtc *crtcs;
    int noutput; RROutput *outputs;
    int nmode; XRRModeInfo *modes;
} XRRScreenResources;
typedef struct {
    Time timestamp; int x, y; unsigned int width, height;
    RRMode mode; Rotation rotation; int noutput; RROutput *outputs;
    Rotation rotations; int npossible; RROutput *possible;
} XRRCrtcInfo;

extern Bool XRRQueryExtension(Display*, int*, int*);
extern Status XRRQueryVersion(Display*, int*, int*);
extern XRRScreenConfiguration *XRRGetScreenInfo(Display*, Window);
extern SizeID XRRConfigCurrentConfiguration(XRRScreenConfiguration*, Rotation*);
extern XRRScreenSize *XRRConfigSizes(XRRScreenConfiguration*, int*);
extern Status XRRSetScreenConfig(Display*, XRRScreenConfiguration*, Drawable, int, Rotation, Time);
extern void XRRFreeScreenConfigInfo(XRRScreenConfiguration*);
extern XRRScreenResources *XRRGetScreenResources(Display*, Window);
extern XRRCrtcInfo *XRRGetCrtcInfo(Display*, XRRScreenResources*, RRCrtc);
extern Status XRRSetCrtcConfig(Display*, XRRScreenResources*, RRCrtc, Time, int, int, RRMode, Rotation, RROutput*, int);
extern void XRRFreeScreenResources(XRRScreenResources*);
extern void XRRFreeCrtcInfo(XRRCrtcInfo*);

static int fails, xerrors;
static int errh(Display *d, XErrorEvent *e) { (void)d; xerrors++; printf("[RANDR] XError request=%d code=%d minor=%d\n", e->request_code, e->error_code, e->minor_code); return 0; }
static void check(int ok, const char *what) { printf("[RANDR] %s=%d\n", what, ok ? 1 : 0); if (!ok) fails++; }

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    XSetErrorHandler(errh);
    Display *d = NULL;
    setenv("DISPLAY", "127.0.0.1:0", 1);
    printf("[RANDR] display=127.0.0.1:0\n");
    for (int i = 0; i < 120 && !d; i++) { errno = 0; d = XOpenDisplay(NULL); if (!d) { if (i % 10 == 0) printf("[RANDR] waiting_display=%d errno=%d\n", i, errno); usleep(500000); } }
    if (!d) { printf("[RANDR] XOpenDisplay FAILED\n[RANDR] done\n"); return 2; }
    int ev = 0, err = 0, maj = 0, min = 0;
    Bool ext = XRRQueryExtension(d, &ev, &err);
    Status qv = XRRQueryVersion(d, &maj, &min);
    printf("[RANDR] extension=%d event=%d err=%d version_status=%d version=%d.%d\n", ext, ev, err, qv, maj, min);
    Window root = DefaultRootWindow(d);
    int scr = DefaultScreen(d);
    Window mark = XCreateSimpleWindow(d, root, 20, 20, 600, 400, 4, WhitePixel(d, scr), 0xff0000);
    XMapWindow(d, mark);
    XSync(d, False);
    XWindowAttributes wa;
    XGetWindowAttributes(d, root, &wa);
    printf("[RANDR] root_initial=%dx%d\n", wa.width, wa.height);
    printf("[RANDR] at_initial_hold\n"); sleep(1);
    if (!ext || !qv) { printf("[RANDR] RESULT FAIL no_randr\n[RANDR] done\n"); return 1; }

    int switched = 0;
    if (maj > 1 || (maj == 1 && min >= 2)) {
        XRRScreenResources *res = XRRGetScreenResources(d, root);
        if (!res) { printf("[RANDR] GetScreenResources=NULL\n"); }
        else {
            printf("[RANDR] rr12 modes=%d crtcs=%d outputs=%d\n", res->nmode, res->ncrtc, res->noutput);
            RRMode mode640 = 0;
            for (int i = 0; i < res->nmode; i++) {
                XRRModeInfo *m = &res->modes[i];
                char nm[64]; int n = (int)m->nameLength; if (n > 63) n = 63;
                memcpy(nm, m->name, (size_t)n); nm[n] = 0;
                printf("[RANDR] mode id=%lu %ux%u name=%s\n", m->id, m->width, m->height, nm);
                if (m->width == 640 && m->height == 480) mode640 = m->id;
            }
            for (int i = 0; i < res->ncrtc; i++) {
                XRRCrtcInfo *ci = XRRGetCrtcInfo(d, res, res->crtcs[i]);
                if (!ci) continue;
                printf("[RANDR] crtc id=%lu %ux%u mode=%lu noutput=%d\n", res->crtcs[i], ci->width, ci->height, ci->mode, ci->noutput);
                if (i == 0 && ci->mode && ci->noutput > 0) {
                    RRMode om = ci->mode; Rotation orot = ci->rotation;
                    RROutput *outs = ci->outputs; int nout = ci->noutput;
                    if (mode640) {
                        xerrors = 0;
                        Status sr = XRRSetCrtcConfig(d, res, res->crtcs[i], ci->timestamp, 0, 0, mode640, RR_Rotate_0, outs, nout);
                        XSync(d, False);
                        XRRCrtcInfo *ci2 = XRRGetCrtcInfo(d, res, res->crtcs[i]);
                        printf("[RANDR] set640 rc=%d xerr=%d now=%ux%u mode=%lu\n", sr, xerrors, ci2 ? ci2->width : 0, ci2 ? ci2->height : 0, ci2 ? ci2->mode : 0);
                        int ok640 = (sr == RRSetConfigSuccess && xerrors == 0 && ci2 && ci2->width == 640 && ci2->height == 480);
                        if (ci2) XRRFreeCrtcInfo(ci2);
                        if (ok640) { printf("[RANDR] at_640_hold\n"); sleep(3); }
                        /* 恢复原模式 */
                        xerrors = 0;
                        Status rr = XRRSetCrtcConfig(d, res, res->crtcs[i], ci->timestamp, ci->x, ci->y, om, orot, outs, nout);
                        XSync(d, False);
                        XRRCrtcInfo *ci3 = XRRGetCrtcInfo(d, res, res->crtcs[i]);
                        printf("[RANDR] restore rc=%d xerr=%d now=%ux%u mode=%lu\n", rr, xerrors, ci3 ? ci3->width : 0, ci3 ? ci3->height : 0, ci3 ? ci3->mode : 0);
                        int okrest = (rr == RRSetConfigSuccess && xerrors == 0 && ci3 && ci3->width == 1024 && ci3->height == 768);
                        if (ci3) XRRFreeCrtcInfo(ci3);
                        check(ok640, "rr12_switch_640x480");
                        check(okrest, "rr12_restore_1024x768");
                        printf("[RANDR] at_1024_hold\n"); sleep(1);
                        switched = 1;
                    } else printf("[RANDR] rr12_no_640x480_mode\n");
                }
                XRRFreeCrtcInfo(ci);
                if (i == 0 && switched) break;
            }
            XRRFreeScreenResources(res);
        }
    }
    if (!switched) {
        XRRScreenConfiguration *cfg = XRRGetScreenInfo(d, root);
        if (!cfg) { check(0, "rr11_screen_info"); }
        else {
            Rotation rot = RR_Rotate_0;
            SizeID cur = XRRConfigCurrentConfiguration(cfg, &rot);
            int nsz = 0; XRRScreenSize *sizes = XRRConfigSizes(cfg, &nsz);
            printf("[RANDR] rr11 current=%u rot=%u sizes=%d\n", cur, rot, nsz);
            int idx640 = -1;
            for (int i = 0; i < nsz; i++) {
                printf("[RANDR] rr11 size[%d]=%dx%d\n", i, sizes[i].width, sizes[i].height);
                if (sizes[i].width == 640 && sizes[i].height == 480) idx640 = i;
            }
            if (idx640 < 0 || cur >= nsz) { check(0, "rr11_has_640x480"); }
            else {
                xerrors = 0;
                Status sr = XRRSetScreenConfig(d, cfg, root, idx640, rot, CurrentTime);
                XSync(d, False);
                XGetWindowAttributes(d, root, &wa);
                Rotation r2 = RR_Rotate_0; SizeID now = XRRConfigCurrentConfiguration(cfg, &r2);
                printf("[RANDR] rr11_set640 rc=%d xerr=%d root=%dx%d cfg_now=%u\n", sr, xerrors, wa.width, wa.height, now);
                check(sr == RRSetConfigSuccess && xerrors == 0 && wa.width == 640 && wa.height == 480, "rr11_switch_640x480");
                printf("[RANDR] at_640_hold\n"); sleep(3);
                xerrors = 0;
                Status rr = XRRSetScreenConfig(d, cfg, root, cur, rot, CurrentTime);
                XSync(d, False);
                XGetWindowAttributes(d, root, &wa);
                Rotation r3 = RR_Rotate_0; SizeID now2 = XRRConfigCurrentConfiguration(cfg, &r3);
                printf("[RANDR] rr11_restore rc=%d xerr=%d root=%dx%d cfg_now=%u\n", rr, xerrors, wa.width, wa.height, now2);
                check(rr == RRSetConfigSuccess && xerrors == 0 && wa.width == 1024 && wa.height == 768, "rr11_restore_1024x768");
                printf("[RANDR] at_1024_hold\n"); sleep(1);
            }
            XRRFreeScreenConfigInfo(cfg);
        }
    }
    printf("[RANDR] RESULT %s fails=%d\n", fails == 0 ? "PASS" : "FAIL", fails);
    printf("[RANDR] done\n");
    XCloseDisplay(d);
    return fails == 0 ? 0 : 1;
}
