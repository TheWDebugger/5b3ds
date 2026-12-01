/*
 * cv2d.c -- CanvasRenderingContext2D for QuickJS on the 3DS (software rendering with plutovg).
 *
 * Model
 *  - A "canvas" is an id handed out by __cvNew. Its pixel surface is allocated lazily, because
 *    5b.js rasterises ~1100 SVGs onto canvases several times their logical size just to draw one
 *    image on them. If the first thing drawn on a fresh canvas is a single sprite stretched over
 *    the whole canvas, the canvas just remembers that sprite ("alias") and costs no memory.
 *    Any other operation materialises a real surface (and replays the alias into it).
 *  - A "sprite" is a rectangle of a texture atlas (romfs:/assets/atlas_NN.tex, PTX1 format)
 *    plus trim offsets; atlases are decoded on first use into premultiplied ARGB32.
 *  - The context keeps its own copy of fillStyle/font/etc. and applies it before each draw, so
 *    save()/restore() only need to track that small struct next to plutovg's own state.
 */
#include <ctype.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cv2d.h"
#include "../platform.h"

/* ------------------------------------------------------------------------------------------ */
/* data                                                                                        */
/* ------------------------------------------------------------------------------------------ */

#define MAX_SURFACE_BYTES (12u * 1024u * 1024u)
#define STATE_STACK 32

typedef struct Ctx Ctx;

typedef struct {
    int w, h;
    plutovg_surface_t *surf;  /* NULL until materialised */
    int alias;                /* sprite index drawn over the whole canvas, or -1 */
    Ctx *ctx;
    int failed;
} Canvas;

typedef struct {
    char path[96];
    plutovg_surface_t *surf;
    int tried;
} Atlas;

typedef struct {
    int atlas;
    int x, y, w, h;           /* trimmed rect in atlas pixels */
    float ox, oy, fw, fh;     /* trim offset and full frame size, atlas pixels */
    float dw, dh;             /* logical image size (what JS sees as width/height) */
    plutovg_surface_t *view;  /* lazily created window onto the atlas */
} Sprite;

typedef struct {
    plutovg_color_t fill, stroke;
    char fill_s[48], stroke_s[48], font_s[64];
    float alpha, line_width, font_size;
    int bold, italic;
    int align;     /* 0 left/start, 1 center, 2 right/end */
    int baseline;  /* 0 alphabetic 1 top 2 hanging 3 middle 4 bottom */
    int op;        /* plutovg_operator_t */
    char op_s[24];
} State;

struct Ctx {
    Canvas *cv;
    plutovg_canvas_t *pc;
    State st;
    State stack[STATE_STACK];
    int sp;
};

static Canvas **g_cv;     static int g_ncv, g_capcv;
static Atlas *g_atlas;    static int g_natlas, g_capatlas;
static Sprite *g_sp;      static int g_nsp, g_capsp;
static plutovg_font_face_t *g_face[4];
static JSClassID g_ctx_class;
static JSAtom g_a_sp, g_a_id;

/* ------------------------------------------------------------------------------------------ */
/* small helpers                                                                               */
/* ------------------------------------------------------------------------------------------ */

static void *grow(void *arr, int *cap, int n, size_t esz)
{
    if (n < *cap) return arr;
    int ncap = *cap ? *cap * 2 : 64;
    void *p = realloc(arr, (size_t)ncap * esz);
    if (!p) return NULL;
    *cap = ncap;
    return p;
}

static float argf(JSContext *c, int argc, JSValueConst *argv, int i)
{
    double d = 0;
    if (i < argc && JS_ToFloat64(c, &d, argv[i]) < 0) return 0;
    return isfinite(d) ? (float)d : 0.0f;
}

static int args_finite(JSContext *c, int argc, JSValueConst *argv, int n)
{
    for (int i = 0; i < n && i < argc; i++) {
        double d;
        if (JS_ToFloat64(c, &d, argv[i]) < 0 || !isfinite(d)) return 0;
    }
    return 1;
}

static Canvas *cv_get(int id)
{
    return (id >= 0 && id < g_ncv) ? g_cv[id] : NULL;
}

plutovg_surface_t *cv2d_surface(int id)
{
    Canvas *cv = cv_get(id);
    return cv ? cv->surf : NULL;
}

/* ------------------------------------------------------------------------------------------ */
/* atlas loading (PTX1: 16-byte header, 8x8 Morton tiles, A,B,G,R bytes)                       */
/* ------------------------------------------------------------------------------------------ */

static plutovg_surface_t *atlas_surface(int idx)
{
    if (idx < 0 || idx >= g_natlas) return NULL;
    Atlas *a = &g_atlas[idx];
    if (a->surf || a->tried) return a->surf;
    a->tried = 1;

    FILE *f = fopen(a->path, "rb");
    if (!f) { fprintf(stderr, "atlas: cannot open %s\n", a->path); return NULL; }
    uint8_t hdr[16];
    if (fread(hdr, 1, 16, f) != 16 || memcmp(hdr, "PTX1", 4) != 0) { fclose(f); return NULL; }
    int w = hdr[4] | (hdr[5] << 8), h = hdr[6] | (hdr[7] << 8);
    if (w <= 0 || h <= 0 || (w & 7) || (h & 7)) { fclose(f); return NULL; }

    plutovg_surface_t *s = plutovg_surface_create(w, h);
    if (!s) { fprintf(stderr, "atlas: out of memory for %dx%d\n", w, h); fclose(f); return NULL; }
    uint8_t *data = plutovg_surface_get_data(s);
    int stride = plutovg_surface_get_stride(s);

    /* Morton lookup, computed once */
    uint8_t lx[64], ly[64];
    for (int i = 0; i < 64; i++) {
        int x = 0, y = 0;
        for (int b = 0; b < 3; b++) { x |= ((i >> (2*b)) & 1) << b; y |= ((i >> (2*b+1)) & 1) << b; }
        lx[i] = (uint8_t)x; ly[i] = (uint8_t)y;
    }

    enum { TILES_PER_READ = 64 };
    static uint8_t buf[TILES_PER_READ * 256];
    int tw = w / 8, total = tw * (h / 8);
    for (int t = 0; t < total; t += TILES_PER_READ) {
        int n = total - t < TILES_PER_READ ? total - t : TILES_PER_READ;
        if (fread(buf, 256, (size_t)n, f) != (size_t)n) break;
        for (int k = 0; k < n; k++) {
            int tx = ((t + k) % tw) * 8, ty = ((t + k) / tw) * 8;
            const uint8_t *p = buf + k * 256;
            for (int i = 0; i < 64; i++, p += 4) {
                uint32_t A = p[0], B = p[1], G = p[2], R = p[3];
                if (A != 255) {
                    uint32_t tR = R * A + 128, tG = G * A + 128, tB = B * A + 128;
                    R = (tR + (tR >> 8)) >> 8; G = (tG + (tG >> 8)) >> 8; B = (tB + (tB >> 8)) >> 8;
                }
                *(uint32_t *)(data + (size_t)(ty + ly[i]) * stride + (size_t)(tx + lx[i]) * 4) =
                    (A << 24) | (R << 16) | (G << 8) | B;
            }
        }
    }
    fclose(f);
    a->surf = s;
    return s;
}

static plutovg_surface_t *sprite_view(Sprite *sp)
{
    if (sp->view) return sp->view;
    plutovg_surface_t *atlas = atlas_surface(sp->atlas);
    if (!atlas) return NULL;
    int stride = plutovg_surface_get_stride(atlas);
    unsigned char *base = plutovg_surface_get_data(atlas) + (size_t)sp->y * stride + (size_t)sp->x * 4;
    sp->view = plutovg_surface_create_for_data(base, sp->w, sp->h, stride);
    return sp->view;
}

/* ------------------------------------------------------------------------------------------ */
/* fonts                                                                                       */
/* ------------------------------------------------------------------------------------------ */

static plutovg_font_face_t *font_face(int bold, int italic)
{
    static const char *names[4] = { "Regular", "Bold", "Italic", "BoldItalic" };
    int i = (bold ? 1 : 0) + (italic ? 2 : 0);
    if (!g_face[i]) {
        char path[128];
        snprintf(path, sizeof path, ROMFS_DIR "fonts/LiberationSans-%s.ttf", names[i]);
        g_face[i] = plutovg_font_face_load_from_file(path, 0);
        if (!g_face[i] && i) g_face[i] = font_face(0, 0);  /* degrade gracefully */
    }
    return g_face[i];
}

static void parse_font(State *st, const char *s)
{
    float size = 10; int bold = 0, italic = 0;
    const char *p = s;
    while (*p) {
        while (*p == ' ') p++;
        const char *t = p;
        while (*p && *p != ' ') p++;
        size_t n = (size_t)(p - t);
        if (!n) break;
        char tok[40]; if (n >= sizeof tok) n = sizeof tok - 1;
        memcpy(tok, t, n); tok[n] = 0;
        if (!strcmp(tok, "italic") || !strcmp(tok, "oblique")) italic = 1;
        else if (!strcmp(tok, "bold") || !strcmp(tok, "bolder")) bold = 1;
        else if (strstr(tok, "px") && (isdigit((unsigned char)tok[0]) || tok[0] == '.')) size = (float)atof(tok);
        else if (strstr(tok, "pt") && (isdigit((unsigned char)tok[0]) || tok[0] == '.')) size = (float)atof(tok) * 4.0f / 3.0f;
        else if (isdigit((unsigned char)tok[0]) && !strpbrk(tok, "pxte%")) { if (atoi(tok) >= 600) bold = 1; }
    }
    st->font_size = size > 0 ? size : 10; st->bold = bold; st->italic = italic;
}

/* ------------------------------------------------------------------------------------------ */
/* context state                                                                               */
/* ------------------------------------------------------------------------------------------ */

static void state_defaults(State *st)
{
    memset(st, 0, sizeof *st);
    st->fill = st->stroke = (plutovg_color_t){ 0, 0, 0, 1 };
    strcpy(st->fill_s, "#000000"); strcpy(st->stroke_s, "#000000");
    strcpy(st->font_s, "10px sans-serif");
    st->alpha = 1; st->line_width = 1; st->font_size = 10;
    st->op = PLUTOVG_OPERATOR_SRC_OVER; strcpy(st->op_s, "source-over");
}

static void ctx_reset(Ctx *c)
{
    if (c->pc) { plutovg_canvas_destroy(c->pc); c->pc = NULL; }
    c->sp = 0;
    state_defaults(&c->st);
}

/* Make sure the canvas has real pixels and a plutovg canvas. */
static int ensure(Ctx *c)
{
    Canvas *cv = c->cv;
    if (c->pc) return 1;
    if (cv->failed) return 0;
    if (!cv->surf) {
        if ((size_t)cv->w * (size_t)cv->h * 4 > MAX_SURFACE_BYTES) {
            fprintf(stderr, "surface too big: %dx%d\n", cv->w, cv->h); cv->failed = 1; return 0;
        }
        cv->surf = plutovg_surface_create(cv->w, cv->h);
        if (!cv->surf) { fprintf(stderr, "alloc surface %dx%d failed\n", cv->w, cv->h); cv->failed = 1; return 0; }
    }
    c->pc = plutovg_canvas_create(cv->surf);
    if (!c->pc) { cv->failed = 1; return 0; }
    return 1;
}

/* ------------------------------------------------------------------------------------------ */
/* drawing source (sprite or canvas)                                                           */
/* ------------------------------------------------------------------------------------------ */

typedef struct {
    plutovg_surface_t *surf;
    float fw, fh, ox, oy, w, h;  /* frame size, trim offset, trimmed size (atlas/surface pixels) */
    float iw, ih;                /* image size in JS units */
    int sprite;                  /* sprite index, or -1 */
} Src;

static int src_from_sprite(Src *s, int idx, float iw, float ih)
{
    if (idx < 0 || idx >= g_nsp) return 0;
    Sprite *sp = &g_sp[idx];
    s->surf = sprite_view(sp);
    if (!s->surf) return 0;
    s->fw = sp->fw; s->fh = sp->fh; s->ox = sp->ox; s->oy = sp->oy; s->w = (float)sp->w; s->h = (float)sp->h;
    s->iw = iw > 0 ? iw : sp->dw; s->ih = ih > 0 ? ih : sp->dh;
    s->sprite = idx;
    return s->fw > 0 && s->fh > 0;
}

static int src_from_canvas(Src *s, Canvas *cv)
{
    if (cv->surf) {
        s->surf = cv->surf; s->fw = s->w = (float)cv->w; s->fh = s->h = (float)cv->h;
        s->ox = s->oy = 0; s->iw = (float)cv->w; s->ih = (float)cv->h; s->sprite = -1;
        return 1;
    }
    if (cv->alias >= 0) return src_from_sprite(s, cv->alias, (float)cv->w, (float)cv->h);
    return 0;  /* never drawn to: transparent */
}

static void paint_common(Ctx *c)
{
    plutovg_canvas_set_opacity(c->pc, c->st.alpha);
    plutovg_canvas_set_operator(c->pc, (plutovg_operator_t)c->st.op);
}

static void draw_src(Ctx *c, const Src *s, float sx, float sy, float sw, float sh,
                     float dx, float dy, float dw, float dh)
{
    if (!(sw > 0 && sh > 0 && dw > 0 && dh > 0)) return;
    float kx = dw / sw, ky = dh / sh;
    float ux = s->iw / s->fw, uy = s->ih / s->fh;           /* JS units per frame pixel */
    float px = (s->ox * ux - sx) * kx + dx, py = (s->oy * uy - sy) * ky + dy;
    float pw = s->w * ux * kx, ph = s->h * uy * ky;
    float x0 = fmaxf(px, dx), x1 = fminf(px + pw, dx + dw);
    float y0 = fmaxf(py, dy), y1 = fminf(py + ph, dy + dh);
    if (x1 <= x0 || y1 <= y0) return;
    plutovg_matrix_t m = { ux * kx, 0, 0, uy * ky, px, py };
    plutovg_canvas_set_texture(c->pc, s->surf, PLUTOVG_TEXTURE_TYPE_PLAIN, 1.0f, &m);
    paint_common(c);
    plutovg_canvas_fill_rect(c->pc, x0, y0, x1 - x0, y1 - y0);
}

/* ------------------------------------------------------------------------------------------ */
/* JS: context object                                                                          */
/* ------------------------------------------------------------------------------------------ */

static void ctx_finalizer(JSRuntime *rt, JSValue val)
{
    (void)rt;
    Ctx *c = JS_GetOpaque(val, g_ctx_class);
    if (!c) return;
    if (c->pc) plutovg_canvas_destroy(c->pc);
    if (c->cv) c->cv->ctx = NULL;
    free(c);
}

static Ctx *getctx(JSContext *cx, JSValueConst this_val)
{
    return JS_GetOpaque2(cx, this_val, g_ctx_class);
}

#define CTX() Ctx *c = getctx(cx, this_val); if (!c) return JS_EXCEPTION
#define NEED() if (!ensure(c)) return JS_UNDEFINED
#define F(i) argf(cx, argc, argv, (i))

/* ---- state ---- */
static JSValue m_save(JSContext *cx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    CTX(); NEED(); (void)argc; (void)argv;
    if (c->sp >= STATE_STACK) return JS_UNDEFINED;
    c->stack[c->sp++] = c->st;
    plutovg_canvas_save(c->pc);
    return JS_UNDEFINED;
}

static JSValue m_restore(JSContext *cx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    CTX(); NEED(); (void)argc; (void)argv;
    if (c->sp <= 0) return JS_UNDEFINED;
    c->st = c->stack[--c->sp];
    plutovg_canvas_restore(c->pc);
    return JS_UNDEFINED;
}

static JSValue m_reset(JSContext *cx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    CTX(); (void)argc; (void)argv;
    ctx_reset(c);
    return JS_UNDEFINED;
}

/* ---- transforms ---- */
static JSValue m_translate(JSContext *cx, JSValueConst this_val, int argc, JSValueConst *argv)
{ CTX(); NEED(); if (args_finite(cx, argc, argv, 2)) plutovg_canvas_translate(c->pc, F(0), F(1)); return JS_UNDEFINED; }
static JSValue m_scale(JSContext *cx, JSValueConst this_val, int argc, JSValueConst *argv)
{ CTX(); NEED(); if (args_finite(cx, argc, argv, 2)) plutovg_canvas_scale(c->pc, F(0), F(1)); return JS_UNDEFINED; }
static JSValue m_rotate(JSContext *cx, JSValueConst this_val, int argc, JSValueConst *argv)
{ CTX(); NEED(); if (args_finite(cx, argc, argv, 1)) plutovg_canvas_rotate(c->pc, F(0)); return JS_UNDEFINED; }
static JSValue m_transform(JSContext *cx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    CTX(); NEED();
    if (args_finite(cx, argc, argv, 6)) {
        plutovg_matrix_t m = { F(0), F(1), F(2), F(3), F(4), F(5) };
        plutovg_canvas_transform(c->pc, &m);
    }
    return JS_UNDEFINED;
}
static JSValue m_setTransform(JSContext *cx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    CTX(); NEED();
    if (args_finite(cx, argc, argv, 6)) {
        plutovg_matrix_t m = { F(0), F(1), F(2), F(3), F(4), F(5) };
        plutovg_canvas_set_matrix(c->pc, &m);
    }
    return JS_UNDEFINED;
}

/* ---- paths ---- */
static JSValue m_beginPath(JSContext *cx, JSValueConst this_val, int argc, JSValueConst *argv)
{ CTX(); NEED(); (void)argc; (void)argv; plutovg_canvas_new_path(c->pc); return JS_UNDEFINED; }
static JSValue m_closePath(JSContext *cx, JSValueConst this_val, int argc, JSValueConst *argv)
{ CTX(); NEED(); (void)argc; (void)argv; plutovg_canvas_close_path(c->pc); return JS_UNDEFINED; }
static JSValue m_moveTo(JSContext *cx, JSValueConst this_val, int argc, JSValueConst *argv)
{ CTX(); NEED(); if (args_finite(cx, argc, argv, 2)) plutovg_canvas_move_to(c->pc, F(0), F(1)); return JS_UNDEFINED; }
static JSValue m_lineTo(JSContext *cx, JSValueConst this_val, int argc, JSValueConst *argv)
{ CTX(); NEED(); if (args_finite(cx, argc, argv, 2)) plutovg_canvas_line_to(c->pc, F(0), F(1)); return JS_UNDEFINED; }
static JSValue m_quadraticCurveTo(JSContext *cx, JSValueConst this_val, int argc, JSValueConst *argv)
{ CTX(); NEED(); if (args_finite(cx, argc, argv, 4)) plutovg_canvas_quad_to(c->pc, F(0), F(1), F(2), F(3)); return JS_UNDEFINED; }
static JSValue m_bezierCurveTo(JSContext *cx, JSValueConst this_val, int argc, JSValueConst *argv)
{ CTX(); NEED(); if (args_finite(cx, argc, argv, 6)) plutovg_canvas_cubic_to(c->pc, F(0), F(1), F(2), F(3), F(4), F(5)); return JS_UNDEFINED; }
static JSValue m_arc(JSContext *cx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    CTX(); NEED();
    if (args_finite(cx, argc, argv, 5)) {
        int ccw = argc > 5 && JS_ToBool(cx, argv[5]) > 0;
        plutovg_canvas_arc(c->pc, F(0), F(1), F(2), F(3), F(4), ccw);
    }
    return JS_UNDEFINED;
}
static JSValue m_rect(JSContext *cx, JSValueConst this_val, int argc, JSValueConst *argv)
{ CTX(); NEED(); if (args_finite(cx, argc, argv, 4)) plutovg_canvas_rect(c->pc, F(0), F(1), F(2), F(3)); return JS_UNDEFINED; }
static JSValue m_roundRect(JSContext *cx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    CTX(); NEED();
    if (!args_finite(cx, argc, argv, 4)) return JS_UNDEFINED;
    float r = 0;
    if (argc > 4) {
        if (JS_IsObject(argv[4])) {  /* array of radii: use the first */
            JSValue v = JS_GetPropertyUint32(cx, argv[4], 0);
            double d = 0; if (JS_ToFloat64(cx, &d, v) == 0 && isfinite(d)) r = (float)d;
            JS_FreeValue(cx, v);
        } else r = F(4);
    }
    if (r < 0) r = 0;
    plutovg_canvas_round_rect(c->pc, F(0), F(1), F(2), F(3), r, r);
    return JS_UNDEFINED;
}

/* ---- painting ---- */
static void set_color(Ctx *c, const plutovg_color_t *col)
{
    plutovg_canvas_set_color(c->pc, col);
    paint_common(c);
}

static JSValue m_fill(JSContext *cx, JSValueConst this_val, int argc, JSValueConst *argv)
{ CTX(); NEED(); (void)argc; (void)argv; set_color(c, &c->st.fill); plutovg_canvas_fill_preserve(c->pc); return JS_UNDEFINED; }
static JSValue m_stroke(JSContext *cx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    CTX(); NEED(); (void)argc; (void)argv;
    set_color(c, &c->st.stroke);
    plutovg_canvas_set_line_width(c->pc, c->st.line_width);
    plutovg_canvas_stroke_preserve(c->pc);
    return JS_UNDEFINED;
}
static JSValue m_clip(JSContext *cx, JSValueConst this_val, int argc, JSValueConst *argv)
{ CTX(); NEED(); (void)argc; (void)argv; plutovg_canvas_clip_preserve(c->pc); return JS_UNDEFINED; }

static JSValue m_fillRect(JSContext *cx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    CTX(); NEED();
    if (args_finite(cx, argc, argv, 4)) { set_color(c, &c->st.fill); plutovg_canvas_fill_rect(c->pc, F(0), F(1), F(2), F(3)); }
    return JS_UNDEFINED;
}
static JSValue m_strokeRect(JSContext *cx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    CTX(); NEED();
    if (args_finite(cx, argc, argv, 4)) {
        set_color(c, &c->st.stroke);
        plutovg_canvas_set_line_width(c->pc, c->st.line_width);
        plutovg_canvas_stroke_rect(c->pc, F(0), F(1), F(2), F(3));
    }
    return JS_UNDEFINED;
}
static JSValue m_clearRect(JSContext *cx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    CTX(); NEED();
    if (args_finite(cx, argc, argv, 4)) {
        plutovg_color_t clear = { 0, 0, 0, 0 };
        plutovg_canvas_set_color(c->pc, &clear);
        plutovg_canvas_set_opacity(c->pc, 1.0f);
        plutovg_canvas_set_operator(c->pc, PLUTOVG_OPERATOR_SRC);
        plutovg_canvas_fill_rect(c->pc, F(0), F(1), F(2), F(3));
    }
    return JS_UNDEFINED;
}

/* ---- images ---- */
static int resolve_src(JSContext *cx, JSValueConst img, Src *s)
{
    int ok = 0;
    JSValue v = JS_GetProperty(cx, img, g_a_sp);
    int32_t idx = -1;
    if (!JS_IsException(v) && !JS_IsUndefined(v) && JS_ToInt32(cx, &idx, v) == 0 && idx >= 0)
        ok = src_from_sprite(s, idx, 0, 0);
    JS_FreeValue(cx, v);
    if (ok || idx >= 0) return ok;

    v = JS_GetProperty(cx, img, g_a_id);
    int32_t id = -1;
    if (!JS_IsException(v) && !JS_IsUndefined(v) && JS_ToInt32(cx, &id, v) == 0) {
        Canvas *cv = cv_get(id);
        if (cv) ok = src_from_canvas(s, cv);
    }
    JS_FreeValue(cx, v);
    return ok;
}

static JSValue m_drawImage(JSContext *cx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    CTX();
    if (argc < 3 || !JS_IsObject(argv[0])) return JS_UNDEFINED;
    if (argc == 4 || argc == 6 || argc == 7 || argc == 8) return JS_UNDEFINED;
    Src s;
    if (!resolve_src(cx, argv[0], &s)) return JS_UNDEFINED;

    float sx, sy, sw, sh, dx, dy, dw, dh;
    if (argc >= 9) {
        sx = F(1); sy = F(2); sw = F(3); sh = F(4); dx = F(5); dy = F(6); dw = F(7); dh = F(8);
    } else {
        sx = 0; sy = 0; sw = s.iw; sh = s.ih; dx = F(1); dy = F(2);
        dw = argc >= 5 ? F(3) : s.iw; dh = argc >= 5 ? F(4) : s.ih;
    }

    /* Alias shortcut: first thing drawn on a fresh canvas is one sprite stretched over all of it. */
    Canvas *cv = c->cv;
    if (!c->pc && !cv->surf && cv->alias < 0 && s.sprite >= 0 && c->st.alpha == 1.0f &&
        c->st.op == PLUTOVG_OPERATOR_SRC_OVER && argc < 9 &&
        fabsf(dx) < 0.5f && fabsf(dy) < 0.5f && fabsf(dw - cv->w) < 0.5f && fabsf(dh - cv->h) < 0.5f) {
        cv->alias = s.sprite;
        return JS_UNDEFINED;
    }
    if (!ensure(c)) return JS_UNDEFINED;
    draw_src(c, &s, sx, sy, sw, sh, dx, dy, dw, dh);
    return JS_UNDEFINED;
}

/* ---- text ---- */
static void text_face(Ctx *c, plutovg_font_face_t **face, float *size)
{
    *face = font_face(c->st.bold, c->st.italic);
    *size = c->st.font_size;
}

static JSValue m_measureText(JSContext *cx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    CTX();
    size_t len = 0;
    const char *txt = argc > 0 ? JS_ToCStringLen(cx, &len, argv[0]) : NULL;
    float w = 0;
    plutovg_font_face_t *face; float size;
    text_face(c, &face, &size);
    if (txt && face) w = plutovg_font_face_text_extents(face, size, txt, (int)len, PLUTOVG_TEXT_ENCODING_UTF8, NULL);
    if (txt) JS_FreeCString(cx, txt);
    JSValue o = JS_NewObject(cx);
    JS_SetPropertyStr(cx, o, "width", JS_NewFloat64(cx, w));
    return o;
}

static JSValue m_fillText(JSContext *cx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    CTX();
    size_t len = 0;
    const char *txt = argc > 0 ? JS_ToCStringLen(cx, &len, argv[0]) : NULL;
    if (!txt) return JS_UNDEFINED;
    double dx = 0, dy = 0;
    JS_ToFloat64(cx, &dx, argc > 1 ? argv[1] : JS_UNDEFINED);
    JS_ToFloat64(cx, &dy, argc > 2 ? argv[2] : JS_UNDEFINED);
    if (!isfinite(dx) || !isfinite(dy) || !ensure(c)) { JS_FreeCString(cx, txt); return JS_UNDEFINED; }

    plutovg_font_face_t *face; float size;
    text_face(c, &face, &size);
    if (face && len) {
        float x = (float)dx, y = (float)dy;
        float w = plutovg_font_face_text_extents(face, size, txt, (int)len, PLUTOVG_TEXT_ENCODING_UTF8, NULL);
        if (c->st.align == 1) x -= w * 0.5f; else if (c->st.align == 2) x -= w;
        float asc, desc;  /* desc is negative */
        plutovg_font_face_get_metrics(face, size, &asc, &desc, NULL, NULL);
        switch (c->st.baseline) {
            case 1: y += asc; break;                      /* top */
            case 2: y += asc * 0.8f; break;               /* hanging */
            case 3: y += (asc + desc) * 0.5f; break;      /* middle */
            case 4: y += desc; break;                     /* bottom */
            default: break;                               /* alphabetic */
        }
        plutovg_canvas_set_font(c->pc, face, size);
        set_color(c, &c->st.fill);
        plutovg_canvas_fill_text(c->pc, txt, (int)len, PLUTOVG_TEXT_ENCODING_UTF8, x, y);
    }
    JS_FreeCString(cx, txt);
    return JS_UNDEFINED;
}

/* ---- accessor properties ---- */
enum { P_FILL, P_STROKE, P_FONT, P_ALIGN, P_BASE, P_ALPHA, P_LW, P_COMP };

static const char *const k_align[] = { "left", "center", "right" };
static const char *const k_base[] = { "alphabetic", "top", "hanging", "middle", "bottom" };

static JSValue p_get(JSContext *cx, JSValueConst this_val, int magic)
{
    CTX();
    switch (magic) {
        case P_FILL:   return JS_NewString(cx, c->st.fill_s);
        case P_STROKE: return JS_NewString(cx, c->st.stroke_s);
        case P_FONT:   return JS_NewString(cx, c->st.font_s);
        case P_ALIGN:  return JS_NewString(cx, k_align[c->st.align]);
        case P_BASE:   return JS_NewString(cx, k_base[c->st.baseline]);
        case P_ALPHA:  return JS_NewFloat64(cx, c->st.alpha);
        case P_LW:     return JS_NewFloat64(cx, c->st.line_width);
        case P_COMP:   return JS_NewString(cx, c->st.op_s);
    }
    return JS_UNDEFINED;
}

static JSValue p_set(JSContext *cx, JSValueConst this_val, JSValueConst val, int magic)
{
    CTX();
    if (magic == P_ALPHA || magic == P_LW) {
        double d; if (JS_ToFloat64(cx, &d, val) < 0) return JS_EXCEPTION;
        if (!isfinite(d)) return JS_UNDEFINED;
        if (magic == P_ALPHA) { if (d >= 0 && d <= 1) c->st.alpha = (float)d; }
        else if (d > 0) c->st.line_width = (float)d;
        return JS_UNDEFINED;
    }
    size_t len; const char *s = JS_ToCStringLen(cx, &len, val);
    if (!s) return JS_EXCEPTION;
    switch (magic) {
        case P_FILL: case P_STROKE: {
            plutovg_color_t col;
            if (plutovg_color_parse(&col, s, (int)len) > 0) {
                if (magic == P_FILL) { c->st.fill = col; snprintf(c->st.fill_s, sizeof c->st.fill_s, "%s", s); }
                else { c->st.stroke = col; snprintf(c->st.stroke_s, sizeof c->st.stroke_s, "%s", s); }
            }  /* invalid colours are ignored, as in browsers */
            break;
        }
        case P_FONT:
            snprintf(c->st.font_s, sizeof c->st.font_s, "%s", s);
            parse_font(&c->st, s);
            break;
        case P_ALIGN:
            if (!strcmp(s, "center")) c->st.align = 1;
            else if (!strcmp(s, "right") || !strcmp(s, "end")) c->st.align = 2;
            else if (!strcmp(s, "left") || !strcmp(s, "start")) c->st.align = 0;
            break;
        case P_BASE:
            if (!strcmp(s, "top")) c->st.baseline = 1;
            else if (!strcmp(s, "hanging")) c->st.baseline = 2;
            else if (!strcmp(s, "middle")) c->st.baseline = 3;
            else if (!strcmp(s, "bottom") || !strcmp(s, "ideographic")) c->st.baseline = 4;
            else if (!strcmp(s, "alphabetic")) c->st.baseline = 0;
            break;
        case P_COMP: {
            int op = -1;
            if (!strcmp(s, "source-over")) op = PLUTOVG_OPERATOR_SRC_OVER;
            else if (!strcmp(s, "destination-out")) op = PLUTOVG_OPERATOR_DST_OUT;
            else if (!strcmp(s, "destination-over")) op = PLUTOVG_OPERATOR_DST_OVER;
            else if (!strcmp(s, "source-in")) op = PLUTOVG_OPERATOR_SRC_IN;
            else if (!strcmp(s, "source-atop")) op = PLUTOVG_OPERATOR_SRC_ATOP;
            else if (!strcmp(s, "copy")) op = PLUTOVG_OPERATOR_SRC;
            if (op >= 0) { c->st.op = op; snprintf(c->st.op_s, sizeof c->st.op_s, "%s", s); }
            break;
        }
    }
    JS_FreeCString(cx, s);
    return JS_UNDEFINED;
}

#define M(n, l) JS_CFUNC_DEF(#n, l, m_##n)
#define P(n, id) JS_CGETSET_MAGIC_DEF(n, p_get, p_set, id)
static const JSCFunctionListEntry k_ctx_funcs[] = {
    M(save, 0), M(restore, 0), JS_CFUNC_DEF("__reset", 0, m_reset),
    M(translate, 2), M(scale, 2), M(rotate, 1), M(transform, 6), M(setTransform, 6),
    M(beginPath, 0), M(closePath, 0), M(moveTo, 2), M(lineTo, 2), M(quadraticCurveTo, 4),
    M(bezierCurveTo, 6), M(arc, 6), M(rect, 4), M(roundRect, 5),
    M(fill, 0), M(stroke, 0), M(clip, 0), M(fillRect, 4), M(strokeRect, 4), M(clearRect, 4),
    M(drawImage, 3), M(fillText, 3), M(measureText, 1),
    P("fillStyle", P_FILL), P("strokeStyle", P_STROKE), P("font", P_FONT),
    P("textAlign", P_ALIGN), P("textBaseline", P_BASE), P("globalAlpha", P_ALPHA),
    P("lineWidth", P_LW), P("globalCompositeOperation", P_COMP),
};

/* ------------------------------------------------------------------------------------------ */
/* JS: global natives                                                                          */
/* ------------------------------------------------------------------------------------------ */

static int cv_alloc(int w, int h)
{
    Canvas **n = grow(g_cv, &g_capcv, g_ncv, sizeof *g_cv);
    if (!n) return -1;
    g_cv = n;
    Canvas *cv = calloc(1, sizeof *cv);
    if (!cv) return -1;
    cv->w = w > 0 ? w : 1; cv->h = h > 0 ? h : 1; cv->alias = -1;
    g_cv[g_ncv] = cv;
    return g_ncv++;
}

static JSValue f_cvNew(JSContext *cx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    (void)this_val;
    int32_t w = 1, h = 1;
    if (argc > 1) { JS_ToInt32(cx, &w, argv[0]); JS_ToInt32(cx, &h, argv[1]); }
    int id = cv_alloc(w, h);
    return id < 0 ? JS_ThrowOutOfMemory(cx) : JS_NewInt32(cx, id);
}

static JSValue f_cvResize(JSContext *cx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    (void)this_val;
    int32_t id = -1, w = 1, h = 1;
    if (argc > 2) { JS_ToInt32(cx, &id, argv[0]); JS_ToInt32(cx, &w, argv[1]); JS_ToInt32(cx, &h, argv[2]); }
    Canvas *cv = cv_get(id);
    if (!cv) return JS_UNDEFINED;
    if (cv->ctx && cv->ctx->pc) { plutovg_canvas_destroy(cv->ctx->pc); cv->ctx->pc = NULL; }
    if (cv->surf) { plutovg_surface_destroy(cv->surf); cv->surf = NULL; }
    cv->w = w > 0 ? w : 1; cv->h = h > 0 ? h : 1; cv->alias = -1; cv->failed = 0;
    return JS_UNDEFINED;
}

static JSValue f_cv2dCreate(JSContext *cx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    (void)this_val;
    int32_t id = -1;
    if (argc > 0) JS_ToInt32(cx, &id, argv[0]);
    Canvas *cv = cv_get(id);
    if (!cv) return JS_ThrowRangeError(cx, "bad canvas id");
    JSValue o = JS_NewObjectClass(cx, (int)g_ctx_class);
    if (JS_IsException(o)) return o;
    Ctx *c = calloc(1, sizeof *c);
    if (!c) { JS_FreeValue(cx, o); return JS_ThrowOutOfMemory(cx); }
    c->cv = cv; cv->ctx = c;
    state_defaults(&c->st);
    JS_SetOpaque(o, c);
    if (argc > 1) JS_DefinePropertyValueStr(cx, o, "canvas", JS_DupValue(cx, argv[1]), JS_PROP_C_W_E);
    return o;
}

static JSValue f_cvLoadImage(JSContext *cx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    (void)this_val;
    const char *name = argc > 0 ? JS_ToCString(cx, argv[0]) : NULL;
    if (!name) return JS_NewInt32(cx, -1);
    Atlas *n = grow(g_atlas, &g_capatlas, g_natlas, sizeof *g_atlas);
    if (!n) { JS_FreeCString(cx, name); return JS_ThrowOutOfMemory(cx); }
    g_atlas = n;
    Atlas *a = &g_atlas[g_natlas];
    memset(a, 0, sizeof *a);
    /* manifest.json names atlas_NN.png; the baked texture is atlas_NN.tex */
    char base[64]; snprintf(base, sizeof base, "%s", name);
    char *dot = strrchr(base, '.'); if (dot) *dot = 0;
    snprintf(a->path, sizeof a->path, ROMFS_DIR "assets/%s.tex", base);
    JS_FreeCString(cx, name);
    return JS_NewInt32(cx, g_natlas++);
}

static JSValue f_spriteNew(JSContext *cx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    (void)this_val;
    if (argc < 11) return JS_NewInt32(cx, -1);
    Sprite *n = grow(g_sp, &g_capsp, g_nsp, sizeof *g_sp);
    if (!n) return JS_ThrowOutOfMemory(cx);
    g_sp = n;
    Sprite *s = &g_sp[g_nsp];
    memset(s, 0, sizeof *s);
    int32_t a = 0, x = 0, y = 0, w = 0, h = 0;
    JS_ToInt32(cx, &a, argv[0]); JS_ToInt32(cx, &x, argv[1]); JS_ToInt32(cx, &y, argv[2]);
    JS_ToInt32(cx, &w, argv[3]); JS_ToInt32(cx, &h, argv[4]);
    s->atlas = a; s->x = x; s->y = y; s->w = w; s->h = h;
    s->ox = argf(cx, argc, argv, 5); s->oy = argf(cx, argc, argv, 6);
    s->fw = argf(cx, argc, argv, 7); s->fh = argf(cx, argc, argv, 8);
    s->dw = argf(cx, argc, argv, 9); s->dh = argf(cx, argc, argv, 10);
    if (s->w <= 0 || s->h <= 0) { s->w = s->w > 0 ? s->w : 1; s->h = s->h > 0 ? s->h : 1; }
    return JS_NewInt32(cx, g_nsp++);
}

static JSValue f_shot(JSContext *cx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    (void)this_val;
    int32_t id = -1;
    if (argc > 1) JS_ToInt32(cx, &id, argv[0]);
    const char *path = argc > 1 ? JS_ToCString(cx, argv[1]) : NULL;
    int ok = 0;
    if (path) {
        plutovg_surface_t *s = cv2d_surface(id);
        if (s) ok = plutovg_surface_write_to_png(s, path);
        JS_FreeCString(cx, path);
    }
    return JS_NewBool(cx, ok);
}

int cv2d_install(JSContext *cx)
{
    JSRuntime *rt = JS_GetRuntime(cx);
    static const JSClassDef def = { "CanvasRenderingContext2D", ctx_finalizer, NULL, NULL, NULL };
    JS_NewClassID(rt, &g_ctx_class);
    if (JS_NewClass(rt, g_ctx_class, &def) < 0) return -1;
    JSValue proto = JS_NewObject(cx);
    JS_SetPropertyFunctionList(cx, proto, k_ctx_funcs, sizeof k_ctx_funcs / sizeof k_ctx_funcs[0]);
    JS_SetClassProto(cx, g_ctx_class, proto);

    g_a_sp = JS_NewAtom(cx, "_sp");
    g_a_id = JS_NewAtom(cx, "_id");

    JSValue g = JS_GetGlobalObject(cx);
    JS_SetPropertyStr(cx, g, "__cvNew", JS_NewCFunction(cx, f_cvNew, "__cvNew", 2));
    JS_SetPropertyStr(cx, g, "__cvResize", JS_NewCFunction(cx, f_cvResize, "__cvResize", 3));
    JS_SetPropertyStr(cx, g, "__cv2dCreate", JS_NewCFunction(cx, f_cv2dCreate, "__cv2dCreate", 2));
    JS_SetPropertyStr(cx, g, "__cvLoadImage", JS_NewCFunction(cx, f_cvLoadImage, "__cvLoadImage", 1));
    JS_SetPropertyStr(cx, g, "__spriteNew", JS_NewCFunction(cx, f_spriteNew, "__spriteNew", 11));
    JS_SetPropertyStr(cx, g, "__shot", JS_NewCFunction(cx, f_shot, "__shot", 2));
    JS_FreeValue(cx, g);
    return 0;
}

void cv2d_shutdown(void)
{
    /* Process is exiting; the OS reclaims everything. Kept for symmetry / leak checkers. */
    for (int i = 0; i < g_ncv; i++) {
        if (g_cv[i]->ctx) g_cv[i]->ctx->cv = NULL;
        if (g_cv[i]->surf) plutovg_surface_destroy(g_cv[i]->surf);
        free(g_cv[i]);
    }
    free(g_cv); g_cv = NULL; g_ncv = g_capcv = 0;
}
