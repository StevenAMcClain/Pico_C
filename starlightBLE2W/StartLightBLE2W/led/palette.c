#include "palette.h"
#include <math.h>
#include <stddef.h>

#define F(x) ((FLOAT_TYPE)(x))

/* ---------- helpers ---------- */
static FLOAT_TYPE clamp01(FLOAT_TYPE x) { return x < F(0) ? F(0) : (x > F(1) ? F(1) : x); }
static FLOAT_TYPE fmin3(FLOAT_TYPE a, FLOAT_TYPE b, FLOAT_TYPE c) { FLOAT_TYPE m = a < b ? a : b; return m < c ? m : c; }
static FLOAT_TYPE fmax3(FLOAT_TYPE a, FLOAT_TYPE b, FLOAT_TYPE c) { FLOAT_TYPE m = a > b ? a : b; return m > c ? m : c; }
static FLOAT_TYPE fabs_t(FLOAT_TYPE x) { return x < F(0) ? -x : x; }

static FLOAT_TYPE wrap_hue(FLOAT_TYPE h) {
    h = h - F(360) * F(floor((double)(h / F(360))));
    return (h < F(0) || h >= F(360)) ? F(0) : h;
}

/* Chroma c, hue h (deg), match m -> rgb */
static void hue_chroma_to_rgb(FLOAT_TYPE h, FLOAT_TYPE c, FLOAT_TYPE m,
                              FLOAT_TYPE *r, FLOAT_TYPE *g, FLOAT_TYPE *b) {
    FLOAT_TYPE hp = wrap_hue(h) / F(60);
    FLOAT_TYPE x  = c * (F(1) - fabs_t(F(fmod((double)hp, 2.0)) - F(1)));
    FLOAT_TYPE r1 = 0, g1 = 0, b1 = 0;
    switch ((int)hp) {
        case 0:  r1 = c; g1 = x; break;
        case 1:  r1 = x; g1 = c; break;
        case 2:  g1 = c; b1 = x; break;
        case 3:  g1 = x; b1 = c; break;
        case 4:  r1 = x; b1 = c; break;
        default: r1 = c; b1 = x; break;
    }
    *r = r1 + m; *g = g1 + m; *b = b1 + m;
}

/* ---------- basic ---------- */
color_t color_make(FLOAT_TYPE r, FLOAT_TYPE g, FLOAT_TYPE b, FLOAT_TYPE w) {
    color_t c = { r, g, b, w };
    return c;
}

color_t color_clamp(color_t c) {
    return color_make(clamp01(c.r), clamp01(c.g), clamp01(c.b), clamp01(c.w));
}

color_t color_lerp(color_t a, color_t b, FLOAT_TYPE t) {
    return color_make(a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t,
                      a.b + (b.b - a.b) * t, a.w + (b.w - a.w) * t);
}

FLOAT_TYPE color_luma(color_t c) {
    return F(0.2126) * c.r + F(0.7152) * c.g + F(0.0722) * c.b;
}

/* ---------- HSV / HSL ---------- */
color_hsv_t color_to_hsv(color_t c) {
    FLOAT_TYPE mx = fmax3(c.r, c.g, c.b), mn = fmin3(c.r, c.g, c.b), d = mx - mn;
    color_hsv_t o = { F(0), F(0), mx };
    if (mx > F(0)) o.s = d / mx;
    if (d > F(0)) {
        FLOAT_TYPE h;
        if (mx == c.r)      h = F(fmod((double)((c.g - c.b) / d), 6.0));
        else if (mx == c.g) h = (c.b - c.r) / d + F(2);
        else                h = (c.r - c.g) / d + F(4);
        o.h = wrap_hue(h * F(60));
    }
    return o;
}

color_t color_from_hsv(color_hsv_t hsv, FLOAT_TYPE w) {
    FLOAT_TYPE s = clamp01(hsv.s), v = clamp01(hsv.v), r, g, b;
    hue_chroma_to_rgb(hsv.h, v * s, v - v * s, &r, &g, &b);
    return color_clamp(color_make(r, g, b, w));
}

color_hsl_t color_to_hsl(color_t c) {
    FLOAT_TYPE mx = fmax3(c.r, c.g, c.b), mn = fmin3(c.r, c.g, c.b), d = mx - mn;
    color_hsl_t o = { F(0), F(0), (mx + mn) / F(2) };
    if (d > F(0)) {
        o.s = d / (F(1) - fabs_t(F(2) * o.l - F(1)));
        o.h = color_to_hsv(c).h;
    }
    return o;
}

color_t color_from_hsl(color_hsl_t hsl, FLOAT_TYPE w) {
    FLOAT_TYPE s = clamp01(hsl.s), l = clamp01(hsl.l), r, g, b;
    FLOAT_TYPE ch = (F(1) - fabs_t(F(2) * l - F(1))) * s;
    hue_chroma_to_rgb(hsl.h, ch, l - ch / F(2), &r, &g, &b);
    return color_clamp(color_make(r, g, b, w));
}

/* ---------- RGB <-> RGBW ---------- */
color_t color_rgb_to_rgbw(FLOAT_TYPE r, FLOAT_TYPE g, FLOAT_TYPE b) {
    FLOAT_TYPE w = fmin3(r, g, b);
    return color_clamp(color_make(r - w, g - w, b - w, w));
}

color_t color_rgbw_to_rgb(color_t c) {
    return color_clamp(color_make(c.r + c.w, c.g + c.w, c.b + c.w, F(0)));
}

/* ---------- transforms ---------- */
color_t color_scale(color_t c, FLOAT_TYPE k) {
    return color_clamp(color_make(c.r * k, c.g * k, c.b * k, c.w * k));
}

color_t color_invert(color_t c) {
    c = color_clamp(c);
    return color_make(F(1) - c.r, F(1) - c.g, F(1) - c.b, F(1) - c.w);
}

color_t color_gamma(color_t c, FLOAT_TYPE gamma) {
    c = color_clamp(c);
    return color_make(F(pow((double)c.r, (double)gamma)), F(pow((double)c.g, (double)gamma)),
                      F(pow((double)c.b, (double)gamma)), F(pow((double)c.w, (double)gamma)));
}

color_t color_contrast(color_t c, FLOAT_TYPE k) {
    FLOAT_TYPE h = F(0.5);
    return color_clamp(color_make((c.r - h) * k + h, (c.g - h) * k + h,
                                  (c.b - h) * k + h, (c.w - h) * k + h));
}

color_t color_grayscale(color_t c) {
    FLOAT_TYPE y = clamp01(color_luma(c));
    return color_make(y, y, y, clamp01(c.w));
}

color_t color_rotate_hue(color_t c, FLOAT_TYPE degrees) {
    color_hsv_t h = color_to_hsv(c);
    h.h = wrap_hue(h.h + degrees);
    return color_from_hsv(h, c.w);
}

color_t color_saturate(color_t c, FLOAT_TYPE k) {
    color_hsv_t h = color_to_hsv(c);
    h.s = clamp01(h.s * k);
    return color_from_hsv(h, c.w);
}

color_t color_set_value(color_t c, FLOAT_TYPE v) {
    color_hsv_t h = color_to_hsv(c);
    h.v = clamp01(v);
    return color_from_hsv(h, c.w);
}

color_t color_lighten(color_t c, FLOAT_TYPE amt) {
    color_hsl_t h = color_to_hsl(c);
    h.l = clamp01(h.l + amt);
    return color_from_hsl(h, c.w);
}

/* ---------- palette slices ---------- */
bool palette_bank_init(palette_bank_t *bank, color_t *storage, uint32_t count) {
    if (!bank || !storage || count == 0 || count > PALETTE_MAX_COLORS) return false;
    bank->all.colors = storage;
    bank->all.length = (uint16_t)count;
    bank->current = bank->all;
    return true;
}

bool palette_bank_select(palette_bank_t *bank, uint32_t start, uint32_t count) {
    if (!bank || !bank->all.colors) return false;
    if (start > bank->all.length || count > bank->all.length - start) return false;
    bank->current.colors = bank->all.colors + start;
    bank->current.length = (uint16_t)count;
    return true;
}

palette_t palette_slice(palette_t p, uint32_t start, uint32_t count) {
    palette_t s = { p.colors, 0 };
    if (start >= p.length) { s.colors = p.colors + p.length; return s; }
    if (count > p.length - start) count = p.length - start;
    s.colors = p.colors + start;
    s.length = (uint16_t)count;
    return s;
}


/* ---------- default palette ---------- */
#define RGB(r, g, b) { F(r), F(g), F(b), F(0) }

static const color_t default_colors[PAL_DEFAULT_COUNT] = {
    [PAL_BLACK]   = RGB(0, 0, 0),
    [PAL_RED]     = RGB(0.05, 0, 0),
    [PAL_GREEN]   = RGB(0, 0.05, 0),
    [PAL_YELLOW]  = RGB(0.05, 0.05, 0),
    [PAL_BLUE]    = RGB(0, 0, 0.05),
    [PAL_MAGENTA] = RGB(0.05, 0, 0.05),
    [PAL_CYAN]    = RGB(0, 0.05, 0.05),
    [PAL_WHITE]   = RGB(0.05, 0.05, 0.05),
};


#undef RGB

void palette_load_default(palette_t p) {
    for (uint32_t i = 0; i < p.length && i < PAL_DEFAULT_COUNT; i++)
        p.colors[i] = default_colors[i];
}


/* ---------- palette ops ---------- */
void palette_fill(palette_t p, color_t c) {
    for (uint32_t i = 0; i < p.length; i++) p.colors[i] = c;
}

void palette_fill_gradient(palette_t p, color_t a, color_t b) {
    if (p.length == 0) return;
    if (p.length == 1) { p.colors[0] = a; return; }
    FLOAT_TYPE den = F(p.length - 1);
    for (uint32_t i = 0; i < p.length; i++)
        p.colors[i] = color_lerp(a, b, F(i) / den);
}

void palette_fill_rainbow(palette_t p, FLOAT_TYPE sat, FLOAT_TYPE val, FLOAT_TYPE w) {
    for (uint32_t i = 0; i < p.length; i++) {
        color_hsv_t h = { F(360) * F(i) / F(p.length), sat, val };
        p.colors[i] = color_from_hsv(h, w);
    }
}

void palette_copy(palette_t dst, palette_t src) {
    uint32_t n = dst.length < src.length ? dst.length : src.length;
    if (dst.colors == src.colors) return;
    if (dst.colors < src.colors) for (uint32_t i = 0; i < n; i++) dst.colors[i] = src.colors[i];
    else                         for (uint32_t i = n; i-- > 0; )  dst.colors[i] = src.colors[i];
}

void palette_blend(palette_t dst, palette_t a, palette_t b, FLOAT_TYPE t) {
    uint32_t n = dst.length;
    if (a.length < n) n = a.length;
    if (b.length < n) n = b.length;
    for (uint32_t i = 0; i < n; i++) dst.colors[i] = color_lerp(a.colors[i], b.colors[i], t);
}

static void reverse_range(color_t *c, uint32_t n) {
    for (uint32_t i = 0, j = n; i + 1 < j; i++, j--) {
        color_t t = c[i]; c[i] = c[j - 1]; c[j - 1] = t;
    }
}

void palette_reverse(palette_t p) { reverse_range(p.colors, p.length); }

void palette_rotate(palette_t p, int32_t shift) {
    if (p.length < 2) return;
    int64_t k = shift % (int64_t)p.length;
    if (k < 0) k += p.length;               /* positive shift: entries move to higher indices */
    if (k == 0) return;
    uint32_t split = p.length - (uint32_t)k;
    reverse_range(p.colors, split);
    reverse_range(p.colors + split, (uint32_t)k);
    reverse_range(p.colors, p.length);
}

color_t palette_sample(palette_t p, FLOAT_TYPE pos, bool wrap) {
    if (p.length == 0) return color_make(0, 0, 0, 0);
    if (p.length == 1) return p.colors[0];
    FLOAT_TYPE span = wrap ? F(p.length) : F(p.length - 1);
    if (wrap) pos -= F(floor((double)pos));
    else      pos = clamp01(pos);
    FLOAT_TYPE f = pos * span;
    uint32_t i0 = (uint32_t)f;
    FLOAT_TYPE frac = f - F(i0);
    if (i0 >= p.length) { i0 = p.length - 1; frac = 0; }
    uint32_t i1 = i0 + 1;
    if (i1 >= p.length) i1 = wrap ? 0 : p.length - 1;
    return color_lerp(p.colors[i0], p.colors[i1], frac);
}

void palette_apply(palette_t p, color_xform_fn fn, const void *ctx) {
    if (!fn) return;
    for (uint32_t i = 0; i < p.length; i++) p.colors[i] = fn(p.colors[i], ctx);
}

bool palette_apply_at(palette_t p, uint32_t index, color_xform_fn fn, const void *ctx) {
    if (!fn || index >= p.length) return false;
    p.colors[index] = fn(p.colors[index], ctx);
    return true;
}

/* ---------- wrappers ---------- */
static color_t x_scale(color_t c, const void *k)      { return color_scale(c, *(const FLOAT_TYPE *)k); }
static color_t x_invert(color_t c, const void *k)     { (void)k; return color_invert(c); }
static color_t x_gamma(color_t c, const void *k)      { return color_gamma(c, *(const FLOAT_TYPE *)k); }
static color_t x_contrast(color_t c, const void *k)   { return color_contrast(c, *(const FLOAT_TYPE *)k); }
static color_t x_gray(color_t c, const void *k)       { (void)k; return color_grayscale(c); }
static color_t x_hue(color_t c, const void *k)        { return color_rotate_hue(c, *(const FLOAT_TYPE *)k); }
static color_t x_sat(color_t c, const void *k)        { return color_saturate(c, *(const FLOAT_TYPE *)k); }
static color_t x_rgbw(color_t c, const void *k)       { (void)k; return color_rgb_to_rgbw(c.r, c.g, c.b); }

typedef struct { color_t target; FLOAT_TYPE t; } fade_ctx_t;
static color_t x_fade(color_t c, const void *k) {
    const fade_ctx_t *f = (const fade_ctx_t *)k;
    return color_lerp(c, f->target, f->t);
}

void palette_scale(palette_t p, FLOAT_TYPE k)         { palette_apply(p, x_scale, &k); }
void palette_invert(palette_t p)                      { palette_apply(p, x_invert, NULL); }
void palette_gamma(palette_t p, FLOAT_TYPE g)         { palette_apply(p, x_gamma, &g); }
void palette_contrast(palette_t p, FLOAT_TYPE k)      { palette_apply(p, x_contrast, &k); }
void palette_grayscale(palette_t p)                   { palette_apply(p, x_gray, NULL); }
void palette_rotate_hue(palette_t p, FLOAT_TYPE d)    { palette_apply(p, x_hue, &d); }
void palette_saturate(palette_t p, FLOAT_TYPE k)      { palette_apply(p, x_sat, &k); }
void palette_rgb_to_rgbw(palette_t p)                 { palette_apply(p, x_rgbw, NULL); }
void palette_fade_to(palette_t p, color_t target, FLOAT_TYPE t) {
    fade_ctx_t f = { target, t };
    palette_apply(p, x_fade, &f);
}
