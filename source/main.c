/*
 * 5b3ds -- HTML5 BFDIA 5b on QuickJS-ng, for the Nintendo 3DS.
 *
 * Boot order (matches docs/HOST_API.md):
 *   natives -> romfs:/shim/prelude.js -> romfs:/game/5b.js -> romfs:/shim/patches3ds.js
 *   -> __fireOnload() -> loop { input -> __hostKey/__hostPointer, __tick(), present }
 *
 * Screens: the 400x225 frame is shown letterboxed on the top screen; the bottom screen shows the
 * same frame at 320x180 and is the touch surface (touch -> 960x540 game coordinates).
 *
 * Controls: D-Pad / Circle Pad = arrows, A = Space (jump), B = Z (switch character), X = Up,
 *           Y = R (restart), START = Enter, SELECT or L = Shift.  START+SELECT quits.
 *
 * The same file also builds on a desktop (no -D__3DS__) as a headless test harness:
 *   5b3ds_host <frames> <out_prefix> [frame:k:keycode] [frame:c:x,y] [frame:s]
 * See tools/host_test.sh.
 */
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#ifndef __3DS__
#include <unistd.h>
#endif

#include "quickjs.h"
#include "plutovg.h"
#include "core/cv2d.h"
#include "platform.h"

#ifdef __3DS__
#include <3ds.h>
/* Give (almost) all application memory to the normal heap: the six atlases alone are 22 MB.
 * We only need a little linear memory for the GSP/gfx layer. */
u32 __ctru_linear_heap_size = 1 * 1024 * 1024;
#endif

/* ------------------------------------------------------------------------------------------ */
/* logging                                                                                     */
/* ------------------------------------------------------------------------------------------ */

static FILE *g_log;

static void logf_(const char *fmt, ...)
{
    char line[512];
    va_list ap; va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    if (g_log) { fprintf(g_log, "%s\n", line); fflush(g_log); }
#ifndef __3DS__
    fprintf(stderr, "%s\n", line);
#endif
}

static double now_ms(void)
{
#ifdef __3DS__
    return (double)svcGetSystemTick() * 1000.0 / (double)SYSCLOCK_ARM11;
#else
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
#endif
}

/* ------------------------------------------------------------------------------------------ */
/* files                                                                                       */
/* ------------------------------------------------------------------------------------------ */

static char *read_file(const char *path, size_t *out_len)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n < 0) { fclose(f); return NULL; }
    char *buf = malloc((size_t)n + 1);
    if (!buf) { fclose(f); return NULL; }
    size_t got = fread(buf, 1, (size_t)n, f);
    fclose(f);
    buf[got] = 0;
    if (out_len) *out_len = got;
    return buf;
}

/* ------------------------------------------------------------------------------------------ */
/* QuickJS host                                                                                */
/* ------------------------------------------------------------------------------------------ */

static JSRuntime *g_rt;
static JSContext *g_cx;

static void log_exception(JSContext *cx, const char *where)
{
    JSValue ex = JS_GetException(cx);
    const char *msg = JS_ToCString(cx, ex);
    logf_("ERR %s: %s", where, msg ? msg : "?");
    if (msg) JS_FreeCString(cx, msg);
    JSValue st = JS_GetPropertyStr(cx, ex, "stack");
    if (!JS_IsUndefined(st)) {
        const char *s = JS_ToCString(cx, st);
        if (s) { logf_("stack %s", s); JS_FreeCString(cx, s); }
    }
    JS_FreeValue(cx, st);
    JS_FreeValue(cx, ex);
}

static void on_unhandled_rejection(JSContext *cx, JSValueConst promise, JSValueConst reason,
                                   bool is_handled, void *opaque)
{
    (void)promise; (void)opaque;
    if (is_handled) return;
    const char *s = JS_ToCString(cx, reason);
    logf_("unhandled rejection: %s", s ? s : "?");
    if (s) JS_FreeCString(cx, s);
}

static JSValue js_log(JSContext *cx, JSValueConst t, int argc, JSValueConst *argv)
{
    (void)t;
    if (argc > 0) {
        const char *s = JS_ToCString(cx, argv[0]);
        if (s) { logf_("js: %.200s", s); JS_FreeCString(cx, s); }
    }
    return JS_UNDEFINED;
}

static JSValue js_nowMs(JSContext *cx, JSValueConst t, int argc, JSValueConst *argv)
{ (void)t; (void)argc; (void)argv; return JS_NewFloat64(cx, now_ms()); }

/* __readText(kind, name): kind 0 -> romfs:/game/<name>, kind 1 -> romfs:/assets/<name>.
 * Returns the text, or undefined when the file does not exist. */
static JSValue js_readText(JSContext *cx, JSValueConst t, int argc, JSValueConst *argv)
{
    (void)t;
    int32_t kind = 0;
    if (argc < 2) return JS_UNDEFINED;
    JS_ToInt32(cx, &kind, argv[0]);
    const char *name = JS_ToCString(cx, argv[1]);
    if (!name) return JS_UNDEFINED;
    char path[256];
    snprintf(path, sizeof path, ROMFS_DIR "%s/%s", kind ? "assets" : "game", name);
    JS_FreeCString(cx, name);
    size_t len;
    char *buf = read_file(path, &len);
    if (!buf) return JS_UNDEFINED;
    JSValue v = JS_NewStringLen(cx, buf, len);
    free(buf);
    return v;
}

#define SAVE_PATH SDMC_DIR "5b3ds/save.json"

static JSValue js_storeLoad(JSContext *cx, JSValueConst t, int argc, JSValueConst *argv)
{
    (void)t; (void)argc; (void)argv;
    size_t len;
    char *buf = read_file(SAVE_PATH, &len);
    if (!buf) return JS_NULL;
    JSValue v = JS_NewStringLen(cx, buf, len);
    free(buf);
    return v;
}

static JSValue js_storeSave(JSContext *cx, JSValueConst t, int argc, JSValueConst *argv)
{
    (void)t;
    if (argc < 1) return JS_UNDEFINED;
    size_t len;
    const char *s = JS_ToCStringLen(cx, &len, argv[0]);
    if (!s) return JS_UNDEFINED;
    /* write to a temp file first so a crash/power-off cannot truncate the save */
    FILE *f = fopen(SAVE_PATH ".tmp", "wb");
    int ok = f && fwrite(s, 1, len, f) == len;
    if (f) fclose(f);
    if (ok) { remove(SAVE_PATH); ok = rename(SAVE_PATH ".tmp", SAVE_PATH) == 0; }
    if (!ok) { FILE *g = fopen(SAVE_PATH, "wb"); if (g) { ok = fwrite(s, 1, len, g) == len; fclose(g); } }
    if (!ok) logf_("save failed");
    JS_FreeCString(cx, s);
    return JS_UNDEFINED;
}

static int eval_file(const char *path, const char *name, const char *missing_msg)
{
    size_t len;
    char *src = read_file(path, &len);
    if (!src) { logf_("%s", missing_msg); return -1; }
    JSValue r = JS_Eval(g_cx, src, len, name, JS_EVAL_TYPE_GLOBAL);
    free(src);
    int rc = 0;
    if (JS_IsException(r)) { log_exception(g_cx, name); rc = -1; }
    JS_FreeValue(g_cx, r);
    return rc;
}

static void run_jobs(void)
{
    JSContext *c;
    for (;;) {
        int r = JS_ExecutePendingJob(g_rt, &c);
        if (r == 0) break;
        if (r < 0) { log_exception(c, "job"); }
    }
}

/* Call a global function by name with up to 3 numeric/string args; errors are logged. */
static void call_global(const char *fn, int argc, JSValue *args)
{
    JSValue g = JS_GetGlobalObject(g_cx);
    JSValue f = JS_GetPropertyStr(g_cx, g, fn);
    if (JS_IsFunction(g_cx, f)) {
        JSValue r = JS_Call(g_cx, f, g, argc, args);
        if (JS_IsException(r)) log_exception(g_cx, fn);
        JS_FreeValue(g_cx, r);
    }
    JS_FreeValue(g_cx, f);
    JS_FreeValue(g_cx, g);
    for (int i = 0; i < argc; i++) JS_FreeValue(g_cx, args[i]);
}

static void host_key(const char *type, int code)
{
    JSValue a[2] = { JS_NewString(g_cx, type), JS_NewInt32(g_cx, code) };
    call_global("__hostKey", 2, a);
}

static void host_pointer(const char *type, int x, int y)
{
    JSValue a[3] = { JS_NewString(g_cx, type), JS_NewInt32(g_cx, x), JS_NewInt32(g_cx, y) };
    call_global("__hostPointer", 3, a);
}

static int boot(int is_new3ds)
{
    double t0 = now_ms();
    g_rt = JS_NewRuntime();
    if (!g_rt) return -1;
    JS_SetMemoryLimit(g_rt, (size_t)(is_new3ds ? 96 : 40) * 1024 * 1024);
    JS_SetMaxStackSize(g_rt, 512 * 1024);
    JS_SetHostPromiseRejectionTracker(g_rt, on_unhandled_rejection, NULL);
    g_cx = JS_NewContext(g_rt);
    if (!g_cx) return -1;

    JSValue g = JS_GetGlobalObject(g_cx);
    JS_SetPropertyStr(g_cx, g, "__log", JS_NewCFunction(g_cx, js_log, "__log", 1));
    JS_SetPropertyStr(g_cx, g, "__nowMs", JS_NewCFunction(g_cx, js_nowMs, "__nowMs", 0));
    JS_SetPropertyStr(g_cx, g, "__readText", JS_NewCFunction(g_cx, js_readText, "__readText", 2));
    JS_SetPropertyStr(g_cx, g, "__storeLoad", JS_NewCFunction(g_cx, js_storeLoad, "__storeLoad", 0));
    JS_SetPropertyStr(g_cx, g, "__storeSave", JS_NewCFunction(g_cx, js_storeSave, "__storeSave", 1));
    JS_SetPropertyStr(g_cx, g, "__dpr", JS_NewFloat64(g_cx, 1.0));
    JS_FreeValue(g_cx, g);

    if (cv2d_install(g_cx) != 0) { logf_("cv2d_install failed"); return -1; }

    if (eval_file(ROMFS_DIR "shim/prelude.js", "prelude", "missing prelude")) return -1;
    if (eval_file(ROMFS_DIR "game/5b.js", "5b.js", "missing 5b.js")) return -1;
    if (eval_file(ROMFS_DIR "shim/patches3ds.js", "patches3ds", "missing patches3ds.js")) return -1;
    run_jobs();
    call_global("__fireOnload", 0, NULL);
    run_jobs();
    logf_("booted in %.0f ms", now_ms() - t0);
    return 0;
}

static void frame_tick(void)
{
    call_global("__tick", 0, NULL);
    run_jobs();
}

/* ------------------------------------------------------------------------------------------ */
/* presentation                                                                                */
/* ------------------------------------------------------------------------------------------ */

#ifdef __3DS__

/* Framebuffers are column-major, bottom-to-top: pixel (x,y) of a W x 240 screen is at
 * (x*240 + (239-y)) * 3 bytes, stored B,G,R. */
static void present_3ds(plutovg_surface_t *s)
{
    u16 fw, fh;
    u8 *top = gfxGetFramebuffer(GFX_TOP, GFX_LEFT, &fw, &fh);
    u8 *bot = gfxGetFramebuffer(GFX_BOTTOM, GFX_LEFT, &fw, &fh);
    static int clears = 4;
    if (clears > 0) {  /* black letterbox bars in both swap buffers */
        memset(top, 0, 400 * 240 * 3);
        memset(bot, 0, 320 * 240 * 3);
        clears--;
    }
    if (!s) return;
    const uint8_t *src = plutovg_surface_get_data(s);
    int stride = plutovg_surface_get_stride(s);
    int w = plutovg_surface_get_width(s), h = plutovg_surface_get_height(s);
    if (w < GAME_W || h < GAME_H) return;

    const int yoff = (240 - GAME_H) / 2;
    for (int x = 0; x < GAME_W; x++) {
        u8 *d = top + (x * 240 + (239 - yoff)) * 3;
        const uint8_t *p = src + x * 4;
        for (int y = 0; y < GAME_H; y++, d -= 3, p += stride) {
            d[0] = p[0]; d[1] = p[1]; d[2] = p[2];  /* premultiplied over black */
        }
    }
    /* bottom: 400x225 -> 320x180 (nearest), centred vertically at y = 30 */
    for (int x = 0; x < 320; x++) {
        int sx = (x * 5) >> 2;
        u8 *d = bot + (x * 240 + (239 - 30)) * 3;
        for (int y = 0; y < 180; y++, d -= 3) {
            const uint8_t *p = src + ((y * 5) >> 2) * stride + sx * 4;
            d[0] = p[0]; d[1] = p[1]; d[2] = p[2];
        }
    }
    gfxFlushBuffers();
    gfxSwapBuffers();
}

typedef struct { u32 mask; int code; } KeyMap;
static const KeyMap k_map[] = {
    { KEY_LEFT, 37 }, { KEY_UP, 38 }, { KEY_RIGHT, 39 }, { KEY_DOWN, 40 },
    { KEY_X, 38 }, { KEY_A, 32 }, { KEY_B, 90 }, { KEY_Y, 82 },
    { KEY_START, 13 }, { KEY_SELECT | KEY_L, 16 },
};
static const int k_codes[] = { 37, 38, 39, 40, 32, 90, 82, 13, 16 };

static void poll_input_3ds(int *quit)
{
    static int held[sizeof k_codes / sizeof k_codes[0]];
    static int touching, tx, ty;
    hidScanInput();
    u32 down = hidKeysDown(), up = hidKeysUp(), cur = hidKeysHeld();
    if ((cur & KEY_START) && (cur & KEY_SELECT)) { *quit = 1; return; }

    for (size_t i = 0; i < sizeof k_codes / sizeof k_codes[0]; i++) {
        int now = 0;
        for (size_t k = 0; k < sizeof k_map / sizeof k_map[0]; k++)
            if (k_map[k].code == k_codes[i] && (cur & k_map[k].mask)) now = 1;
        if (now != held[i]) { held[i] = now; host_key(now ? "keydown" : "keyup", k_codes[i]); }
    }

    touchPosition t;
    if (cur & KEY_TOUCH) {
        hidTouchRead(&t);
        int gx = t.px * 3;                 /* 320 px wide  -> 960 */
        int gy = ((int)t.py - 30) * 3;     /* 180 px tall at y=30 -> 540 */
        if (gy < 0) gy = 0;
        if (gy > 539) gy = 539;
        if (down & KEY_TOUCH) { host_pointer("pointerdown", gx, gy); touching = 1; }
        else if (touching && (gx != tx || gy != ty)) host_pointer("pointermove", gx, gy);
        tx = gx; ty = gy;
    }
    if (touching && ((up & KEY_TOUCH) || !(cur & KEY_TOUCH))) {
        host_pointer("pointerup", tx, ty);
        touching = 0;
    }
}

int main(int argc, char **argv)
{
    (void)argc; (void)argv;
    gfxInitDefault();                       /* BGR8 on both screens, double buffered */
    romfsInit();
    mkdir(SDMC_DIR "5b3ds", 0777);
    g_log = fopen(SDMC_DIR "5b3ds/log.txt", "w");

    bool is_new = false;
    APT_CheckNew3DS(&is_new);
    if (is_new) osSetSpeedupEnable(true);
    logf_("5b3ds start (%s)", is_new ? "New 3DS" : "Old 3DS");

    int ok = boot(is_new) == 0;
    uint32_t frames = 0;
    double t_fps = now_ms();
    int quit = 0;
    if (!ok) {
        consoleInit(GFX_TOP, NULL);
        printf("5b3ds: boot failed.\nSee sdmc:/5b3ds/log.txt\n\nPress START+SELECT to exit.");
    }
    while (aptMainLoop() && !quit) {
        if (ok) {
            poll_input_3ds(&quit);
            frame_tick();
            present_3ds(cv2d_surface(0));
            frames++;
            if (frames % 600 == 0) {
                double t = now_ms();
                logf_("%u frames, %.1f fps avg over last 600", frames, 600000.0 / (t - t_fps));
                t_fps = t;
            }
        } else {
            hidScanInput();
            if ((hidKeysHeld() & (KEY_START | KEY_SELECT)) == (KEY_START | KEY_SELECT)) break;
            gfxFlushBuffers(); gfxSwapBuffers();
        }
        gspWaitForVBlank();
    }
    logf_("exit after %u frames", frames);
    if (g_log) fclose(g_log);
    cv2d_shutdown();
    romfsExit();
    gfxExit();
    return 0;
}

#else  /* ------------------------------ desktop test harness ------------------------------ */

typedef struct { int frame; char kind; int a, b; } Ev;

int main(int argc, char **argv)
{
    if (argc < 3) { fprintf(stderr, "usage: %s frames out_prefix [f:k:code] [f:c:x,y] [f:s]\n", argv[0]); return 2; }
    int frames = atoi(argv[1]);
    const char *prefix = argv[2];
    Ev ev[256]; int nev = 0;
    for (int i = 3; i < argc && nev < 250; i++) {
        Ev e = {0};
        char k;
        if (sscanf(argv[i], "%d:%c:%d,%d", &e.frame, &k, &e.a, &e.b) >= 2) { e.kind = k; ev[nev++] = e; }
    }
    mkdir(SDMC_DIR, 0777); mkdir(SDMC_DIR "5b3ds", 0777);
    g_log = fopen(SDMC_DIR "5b3ds/log.txt", "w");
    logf_("5b3ds start (host)");
    if (boot(1) != 0) return 1;

    double t0 = now_ms(), busy = 0;
    for (int f = 0; f < frames; f++) {
        for (int i = 0; i < nev; i++) {
            Ev *e = &ev[i];
            if (e->kind == 'k') { if (f == e->frame) host_key("keydown", e->a); if (f == e->frame + 8) host_key("keyup", e->a); }
            if (e->kind == 'c') { if (f == e->frame) host_pointer("pointerdown", e->a, e->b); if (f == e->frame + 8) host_pointer("pointerup", e->a, e->b); }
            if (e->kind == 's' && f == e->frame) {
                char p[512]; snprintf(p, sizeof p, "%s_%04d.png", prefix, f);
                plutovg_surface_t *s = cv2d_surface(0);
                if (s) plutovg_surface_write_to_png(s, p);
            }
        }
        double tb = now_ms();
        frame_tick();
        busy += now_ms() - tb;
        usleep(16667);  /* the game paces itself by wall-clock time */
    }
    logf_("%d frames in %.0f ms (host); %.2f ms/frame spent in __tick", frames, now_ms() - t0, busy / frames);
    char p[512]; snprintf(p, sizeof p, "%s_final.png", prefix);
    plutovg_surface_t *s = cv2d_surface(0);
    if (s) plutovg_surface_write_to_png(s, p);
    JS_FreeContext(g_cx); /* leave runtime for process exit */
    return 0;
}
#endif
