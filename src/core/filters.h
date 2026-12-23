/* filters.h - picture filters ("shaders") for the NES picture. CPU only, no GPU code. */
#ifndef FILTERS_H
#define FILTERS_H
#include <stdint.h>

enum {
    FILTER_SHARP = 0,      /* nearest pixel: blocky, uneven pixel widths at non-integer sizes */
    FILTER_SHARP_SMOOTH,   /* "sharp bilinear": 3x nearest, then smooth scaling: crisp, even pixels */
    FILTER_SMOOTH,         /* plain bilinear: soft, blurry */
    FILTER_SCALE2X,        /* Scale2x (AdvMAME2x / EPX): rounds diagonal edges */
    FILTER_SCALE3X,        /* Scale3x (AdvMAME3x) */
    FILTER_SCALE4X,        /* Scale2x twice: the smoothest edges */
    FILTER_CRT,            /* CRT: scanlines, soft beam, aperture-grille mask (made at the screen size) */
    FILTER_CRT_CURVED,     /* CRT with a curved (bulging) tube, dark rounded edges */
    FILTER_COUNT
};

/* largest picture a filter makes (the CRT filters make the picture at the size it is shown, up to this) */
#define FILTER_MAX_W 1920
#define FILTER_MAX_H 1440
#define FILTER_MAX_PIXELS (FILTER_MAX_W * FILTER_MAX_H)

const char *filter_name(int mode);
int filter_scale(int mode);         /* how many times larger the filtered picture is; 0 = the target size */
int filter_linear(int mode);        /* 1 if the window scaling should be smooth (bilinear) for this mode */
/* size in screen pixels the picture will be shown at (used by the CRT filters; clamped to the maximum) */
void filter_set_target(int w, int h);
/* src: w x h ARGB pixels; dst: room for FILTER_MAX_PIXELS. Sets the result's size. */
void filter_apply(int mode, const uint32_t *src, int w, int h, uint32_t *dst, int *out_w, int *out_h);

#endif
