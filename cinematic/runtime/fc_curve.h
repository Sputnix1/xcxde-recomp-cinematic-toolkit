// F-curves for the freecam sequencer (fc_curve.c), after Blender's: one scalar over frames, keys with per-key
// interpolation of the segment after them, two handles each with Blender's handle types, and easing presets that set
// the handles. Pure: no game, no UI (cinematic/tests/freecam_seq_check.c).
#pragma once
#include <stdint.h>

enum { FC_CONST, FC_LINEAR, FC_BEZIER };                                     // interpolation of the segment after a key
enum { FC_H_AUTO_CLAMPED, FC_H_AUTO, FC_H_VECTOR, FC_H_ALIGNED, FC_H_FREE };   // Blender's handle types
enum { FC_EASE_NONE, FC_EASE_IN, FC_EASE_OUT, FC_EASE_IN_OUT };               // presets that set handles

typedef struct { double f, v; } FcVec2;   // frame, value
typedef struct {
    double f, v;       // the key
    FcVec2 hl, hr;     // its left and right handle, absolute
    uint8_t interp;    // FC_CONST / FC_LINEAR / FC_BEZIER, for the segment after this key
    uint8_t htl, htr;  // handle types
    uint8_t ease;      // FC_EASE_*, for the segment after this key
    uint8_t sel, sel_hl, sel_hr;   // selection (dope sheet, Graph Editor)
    uint8_t const_speed;           // location keys: the segment after it moves at even speed (fc_seq.c)
} FcKey;
typedef struct { FcKey *k; int n, cap; } FcCurve;

// Adds a key at frame (Bezier, auto-clamped) or, when one is on that frame, sets its value. Returns its index.
int fc_curve_insert(FcCurve *c, double frame, double value);
void fc_curve_delete(FcCurve *c, int i);
// Back in frame order after keys moved; of keys on the same frame the selected one stays.
void fc_curve_sort(FcCurve *c);
// Auto, auto-clamped and vector handles from the neighbours, then the easing presets. After any key change.
void fc_curve_recalc(FcCurve *c);
// Drags key i's left (right = 0) or right handle to `to`. Auto and vector types become aligned (both sides), as in
// Blender; an aligned handle keeps the other one on the opposite side of the key at its own length.
void fc_curve_set_handle(FcCurve *c, int i, int right, FcVec2 to);
double fc_curve_eval(const FcCurve *c, double frame);
void fc_curve_free(FcCurve *c);
