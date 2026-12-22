/* palette.h - RGBW color record and palette manager (up to (2^16)-1 colors).
 *
 * Define FLOAT_TYPE before including (e.g. -DFLOAT_TYPE=double); default float.
 * All channel values are nominally 0..1. Hue is in degrees, 0..360.
 *
 * A palette_t is a *slice*: pointer + length into someone else's storage.
 * A palette_bank_t owns the whole array view (all) and the current slice.
 */
#ifndef PALETTE_H
#define PALETTE_H

#include <stdint.h>
#include <stdbool.h>

#ifndef FLOAT_TYPE
#define FLOAT_TYPE float
#endif

#define PALETTE_MAX_COLORS 65535u        /* (2^16)-1: any count/index fits in uint16_t */

/* ---------- color records ---------- */
typedef struct { FLOAT_TYPE r, g, b, w; } color_t;
typedef struct { FLOAT_TYPE h, s, v; }    color_hsv_t;
typedef struct { FLOAT_TYPE h, s, l; }    color_hsl_t;

/* A transform maps one color to another; ctx carries parameters. */
typedef color_t (*color_xform_fn)(color_t c, const void *ctx);

/* ---------- color construction / basic ops ---------- */
color_t color_make(FLOAT_TYPE r, FLOAT_TYPE g, FLOAT_TYPE b, FLOAT_TYPE w);
color_t color_clamp(color_t c);
color_t color_lerp(color_t a, color_t b, FLOAT_TYPE t);   /* all 4 channels */
FLOAT_TYPE color_luma(color_t c);                          /* Rec.709 on RGB only */

/* ---------- color systems ---------- */
color_hsv_t color_to_hsv(color_t c);                       /* ignores w */
color_t     color_from_hsv(color_hsv_t hsv, FLOAT_TYPE w);
color_hsl_t color_to_hsl(color_t c);                       /* ignores w */
color_t     color_from_hsl(color_hsl_t hsl, FLOAT_TYPE w);

/* RGB <-> RGBW: pull the common component of RGB into the white channel. */
color_t color_rgb_to_rgbw(FLOAT_TYPE r, FLOAT_TYPE g, FLOAT_TYPE b);
color_t color_rgbw_to_rgb(color_t c);                      /* folds w back in, w = 0 */

/* ---------- color transforms (all return clamped colors) ---------- */
color_t color_scale(color_t c, FLOAT_TYPE k);              /* brightness, all channels */
color_t color_invert(color_t c);
color_t color_gamma(color_t c, FLOAT_TYPE gamma);          /* x^gamma per channel */
color_t color_contrast(color_t c, FLOAT_TYPE k);           /* pivot at 0.5 */
color_t color_grayscale(color_t c);                        /* rgb -> luma, w kept */
color_t color_rotate_hue(color_t c, FLOAT_TYPE degrees);   /* via HSV */
color_t color_saturate(color_t c, FLOAT_TYPE k);           /* HSV s *= k */
color_t color_set_value(color_t c, FLOAT_TYPE v);          /* HSV v = v */
color_t color_lighten(color_t c, FLOAT_TYPE amt);          /* HSL l += amt */

/* ---------- palette slices ---------- */
typedef struct {
    color_t  *colors;
    uint16_t  length;      /* 0..65535 */
} palette_t;

typedef struct {
    palette_t all;         /* whole backing array */
    palette_t current;     /* slice of `all` */
} palette_bank_t;

/* Wrap caller storage. Fails if count > PALETTE_MAX_COLORS or storage NULL.
 * current is initially the whole array. */
bool      palette_bank_init(palette_bank_t *bank, color_t *storage, uint32_t count);
/* Select current = all[start .. start+count). Fails (no change) if out of range. */
bool      palette_bank_select(palette_bank_t *bank, uint32_t start, uint32_t count);
/* General sub-slice of any palette; range is clamped to what exists. */
palette_t palette_slice(palette_t p, uint32_t start, uint32_t count);

/* ---------- palette operations (act on the slice only) ---------- */
void  palette_fill(palette_t p, color_t c);
void  palette_fill_gradient(palette_t p, color_t a, color_t b);
void  palette_fill_rainbow(palette_t p, FLOAT_TYPE sat, FLOAT_TYPE val, FLOAT_TYPE w);
void  palette_copy(palette_t dst, palette_t src);          /* min(length) entries */
void  palette_blend(palette_t dst, palette_t a, palette_t b, FLOAT_TYPE t);
void  palette_reverse(palette_t p);
void  palette_rotate(palette_t p, int32_t shift);          /* cyclic, in place */
color_t palette_sample(palette_t p, FLOAT_TYPE pos, bool wrap); /* pos 0..1, interpolated */

/* Apply any transform to every entry (or just one index). */
void  palette_apply(palette_t p, color_xform_fn fn, const void *ctx);
bool  palette_apply_at(palette_t p, uint32_t index, color_xform_fn fn, const void *ctx);

/* Convenience wrappers over palette_apply. */
void  palette_scale(palette_t p, FLOAT_TYPE k);
void  palette_invert(palette_t p);
void  palette_gamma(palette_t p, FLOAT_TYPE gamma);
void  palette_contrast(palette_t p, FLOAT_TYPE k);
void  palette_grayscale(palette_t p);
void  palette_rotate_hue(palette_t p, FLOAT_TYPE degrees);
void  palette_saturate(palette_t p, FLOAT_TYPE k);
void  palette_fade_to(palette_t p, color_t target, FLOAT_TYPE t);
void  palette_rgb_to_rgbw(palette_t p);   /* extract white from each entry's RGB */

enum {
    PAL_BLACK = 0, PAL_RED,     PAL_GREEN, PAL_YELLOW,
    PAL_BLUE,      PAL_MAGENTA, PAL_CYAN,  PAL_WHITE,
    PAL_DEFAULT_COUNT            /* 8 */
};

/* Copy the default colours into p (up to min(p.length, 8) entries). */
void palette_load_default(palette_t p);

#endif /* PALETTE_H */
