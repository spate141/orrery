#include "mascot.h"

#include <stdbool.h>
#include <stddef.h>

#include "esp_timer.h"

// A Claude-style mascot built entirely from rounded lv_obj rectangles --
// no paths, no curves, no rotation. See this experience's README, "Why
// the mascot is nothing but rectangles" and "One phase clock, not twenty
// tweens", for the reasoning behind both calls. Every function in
// mascot.h assumes the LVGL lock is already held (status_ui_init /
// status_ui_render, both on the pump timer).
//
// The rig geometry below is not invented -- it's traced from the actual
// mascot's own SVG (rect x/y/w/h dumped straight from the DOM): a single
// rounded body with no separate head, two black eye clusters near the
// body's top rather than a distinct face, four small legs, and two
// asymmetric hands (one low, one raised) rather than symmetric shoulder
// arms. Proportions are carried over; absolute pixel values are rescaled
// to this panel's mascot footprint.

typedef enum {
    MP_SHADOW = 0,
    MP_LEG_1,
    MP_LEG_2,
    MP_LEG_3,
    MP_LEG_4,
    MP_BODY,
    MP_HAND_L,
    MP_EYE_L,
    MP_EYE_R,
    MP_HAND_R,
    MP_PROP,
    MP_COUNT,
} mascot_part_t;

#define CONFETTI_COUNT 10

// Per-part rest geometry, relative to the mascot origin
// (MASCOT_X, MASCOT_GROUND_Y): cx/cy is the part's own center, y negative
// is up. Creation order below is z-order (legs behind the body, the left
// hand and eyes over it, the right hand -- and whatever it's holding --
// drawn last), matching the source SVG's own paint order.
typedef struct {
    int16_t w, h, radius, cx, cy;
} part_rest_t;

static const part_rest_t REST[MP_COUNT] = {
    [MP_SHADOW] = {80, 10, 5, 0, 7},
    [MP_LEG_1] = {15, 18, 7, -38, -9},
    [MP_LEG_2] = {15, 18, 7, -13, -9},
    [MP_LEG_3] = {15, 18, 7, 13, -9},
    [MP_LEG_4] = {15, 18, 7, 38, -9},
    [MP_BODY] = {116, 98, 44, 0, -70},
    [MP_HAND_L] = {23, 25, 9, -71, -58},
    [MP_EYE_L] = {17, 13, 6, -23, -101},
    [MP_EYE_R] = {17, 13, 6, 23, -101},
    [MP_HAND_R] = {23, 25, 9, 71, -123}, // raised, straddling the body's top edge
    [MP_PROP] = {25, 25, 8, 71, -123},   // co-located with the raised hand at rest
};

// Per-frame offset from the rest pose above. int8_t is plenty -- nothing
// in any table below exceeds +/-50.
typedef struct {
    int8_t dx, dy, dw, dh;
} part_delta_t;

typedef struct {
    uint32_t body, eye, shadow;
} palette_colors_t;

// The source mascot is a single uniform orange (body, hands, and legs
// all the same fill) with black eyes -- no two-tone shading. MP_DIM and
// MP_FADED are dimmer, desaturated steps of the same hues, not animated
// fades (see mascot_set_palette's doc comment for why); the eye color
// stays a shade darker than the body in every palette so it never washes
// out against a dimmed body.
static const palette_colors_t PALETTES[] = {
    [MP_NORMAL] = {0xDD775B, 0x140C06, 0x2A1410},
    [MP_DIM] = {0x5C3527, 0x2A1A12, 0x140A08},
    [MP_FADED] = {0x6E4C39, 0x241811, 0x201208},
};

// ---- Animation tables -----------------------------------------------
//
// Every animation is a table of discrete frames, not interpolated tweens
// -- integer-only, and it reads better at arm's length than an eased
// glide (see the README section on the engine design). Unlisted parts in
// a frame default to all-zero (rest pose) via C's {0}-fills-the-rest
// designated-initializer behavior.

// Four legs trot in diagonal pairs (1&3 vs 2&4) rather than a simple
// left/right split -- reads more like a small creature's gait than a
// biped's. The body itself carries the bob (there's no separate head to
// lag behind it); both hands get a light counter-swing.
static const part_delta_t WALK_FRAMES[8][MP_COUNT] = {
    [0] = {[MP_LEG_1] = {8, 0, 0, 0},
           [MP_LEG_3] = {8, 0, 0, 0},
           [MP_LEG_2] = {-8, 0, 0, 0},
           [MP_LEG_4] = {-8, 0, 0, 0},
           [MP_BODY] = {0, -3, 0, 0},
           [MP_EYE_L] = {0, -3, 0, 0},
           [MP_EYE_R] = {0, -3, 0, 0},
           [MP_HAND_L] = {-3, -1, 0, 0},
           [MP_HAND_R] = {3, -1, 0, 0}},
    [1] = {[MP_LEG_1] = {12, 0, 0, 0},
           [MP_LEG_3] = {12, 0, 0, 0},
           [MP_LEG_2] = {-12, 0, 0, 0},
           [MP_LEG_4] = {-12, 0, 0, 0},
           [MP_BODY] = {0, -5, 0, 0},
           [MP_EYE_L] = {0, -5, 0, 0},
           [MP_EYE_R] = {0, -5, 0, 0},
           [MP_HAND_L] = {-4, -2, 0, 0},
           [MP_HAND_R] = {4, -2, 0, 0},
           [MP_SHADOW] = {0, 0, -8, 0}},
    [2] = {[MP_LEG_1] = {8, 0, 0, 0},
           [MP_LEG_3] = {8, 0, 0, 0},
           [MP_LEG_2] = {-8, 0, 0, 0},
           [MP_LEG_4] = {-8, 0, 0, 0},
           [MP_BODY] = {0, -3, 0, 0},
           [MP_EYE_L] = {0, -3, 0, 0},
           [MP_EYE_R] = {0, -3, 0, 0},
           [MP_HAND_L] = {-3, -1, 0, 0},
           [MP_HAND_R] = {3, -1, 0, 0},
           [MP_SHADOW] = {0, 0, -4, 0}},
    [4] = {[MP_LEG_1] = {-8, 0, 0, 0},
           [MP_LEG_3] = {-8, 0, 0, 0},
           [MP_LEG_2] = {8, 0, 0, 0},
           [MP_LEG_4] = {8, 0, 0, 0},
           [MP_BODY] = {0, -3, 0, 0},
           [MP_EYE_L] = {0, -3, 0, 0},
           [MP_EYE_R] = {0, -3, 0, 0},
           [MP_HAND_L] = {3, -1, 0, 0},
           [MP_HAND_R] = {-3, -1, 0, 0}},
    [5] = {[MP_LEG_1] = {-12, 0, 0, 0},
           [MP_LEG_3] = {-12, 0, 0, 0},
           [MP_LEG_2] = {12, 0, 0, 0},
           [MP_LEG_4] = {12, 0, 0, 0},
           [MP_BODY] = {0, -5, 0, 0},
           [MP_EYE_L] = {0, -5, 0, 0},
           [MP_EYE_R] = {0, -5, 0, 0},
           [MP_HAND_L] = {4, -2, 0, 0},
           [MP_HAND_R] = {-4, -2, 0, 0},
           [MP_SHADOW] = {0, 0, -8, 0}},
    [6] = {[MP_LEG_1] = {-8, 0, 0, 0},
           [MP_LEG_3] = {-8, 0, 0, 0},
           [MP_LEG_2] = {8, 0, 0, 0},
           [MP_LEG_4] = {8, 0, 0, 0},
           [MP_BODY] = {0, -3, 0, 0},
           [MP_EYE_L] = {0, -3, 0, 0},
           [MP_EYE_R] = {0, -3, 0, 0},
           [MP_HAND_L] = {3, -1, 0, 0},
           [MP_HAND_R] = {-3, -1, 0, 0},
           [MP_SHADOW] = {0, 0, -4, 0}},
};

// The right hand -- already the "active" one at rest, near the top of
// the body -- twists a little around a swinging accent-colored prop; the
// left hand holds steady as a counterweight, and the body dips slightly,
// looking down at the work.
static const part_delta_t FIDDLE_FRAMES[6][MP_COUNT] = {
    [1] = {[MP_PROP] = {2, -4, 0, 0},
           [MP_HAND_R] = {2, -2, 0, 0},
           [MP_HAND_L] = {-1, 1, 0, 0},
           [MP_BODY] = {0, 1, 0, -1},
           [MP_EYE_L] = {0, 2, 0, -2},
           [MP_EYE_R] = {0, 2, 0, -2}},
    [2] = {[MP_PROP] = {0, -8, 4, 4},
           [MP_HAND_R] = {4, -4, 0, 0},
           [MP_HAND_L] = {-2, 2, 0, 0},
           [MP_BODY] = {0, 2, 0, -2},
           [MP_EYE_L] = {0, 3, 0, -4},
           [MP_EYE_R] = {0, 3, 0, -4}},
    [3] = {[MP_PROP] = {-2, -4, 0, 0},
           [MP_HAND_R] = {2, -2, 0, 0},
           [MP_HAND_L] = {-1, 1, 0, 0},
           [MP_BODY] = {0, 1, 0, -1},
           [MP_EYE_L] = {0, 2, 0, -2},
           [MP_EYE_R] = {0, 2, 0, -2}},
    [5] = {[MP_PROP] = {0, 2, -2, -2}, [MP_EYE_L] = {0, 1, 0, -1}, [MP_EYE_R] = {0, 1, 0, -1}},
};

// 24 frames (not 12) specifically so a blink lands on a single 90ms
// frame instead of a visibly-long 180ms one. With no separate head, the
// eyes carry the full sweep and the body leans at a fraction of it,
// against fixed legs -- since rotation is off the table on this board
// (see README).
static const part_delta_t LOOK_FRAMES[24][MP_COUNT] = {
    [1] = {[MP_EYE_L] = {2, 0, 0, 0}, [MP_EYE_R] = {2, 0, 0, 0}},
    [2] = {[MP_EYE_L] = {4, 0, 0, 0}, [MP_EYE_R] = {4, 0, 0, 0}, [MP_BODY] = {1, 0, 0, 0}},
    [3] = {[MP_EYE_L] = {6, 0, 0, 0}, [MP_EYE_R] = {6, 0, 0, 0}, [MP_BODY] = {1, 0, 0, 0}},
    [4] = {[MP_EYE_L] = {7, 0, 0, 0}, [MP_EYE_R] = {7, 0, 0, 0}, [MP_BODY] = {1, 0, 0, 0}},
    [5] = {[MP_EYE_L] = {7, 0, 0, 0}, [MP_EYE_R] = {7, 0, 0, 0}, [MP_BODY] = {1, 0, 0, 0}},
    [6] = {[MP_EYE_L] = {7, 0, 0, 0}, [MP_EYE_R] = {7, 0, 0, 0}, [MP_BODY] = {1, 0, 0, 0}},
    [7] = {[MP_EYE_L] = {5, 0, 0, 0}, [MP_EYE_R] = {5, 0, 0, 0}, [MP_BODY] = {1, 0, 0, 0}},
    [8] = {[MP_EYE_L] = {2, 0, 0, 0}, [MP_EYE_R] = {2, 0, 0, 0}},
    [11] = {[MP_EYE_L] = {0, 5, 0, -10}, [MP_EYE_R] = {0, 5, 0, -10}}, // blink
    [12] = {[MP_EYE_L] = {-2, 0, 0, 0}, [MP_EYE_R] = {-2, 0, 0, 0}},
    [13] = {[MP_EYE_L] = {-4, 0, 0, 0}, [MP_EYE_R] = {-4, 0, 0, 0}, [MP_BODY] = {-1, 0, 0, 0}},
    [14] = {[MP_EYE_L] = {-6, 0, 0, 0}, [MP_EYE_R] = {-6, 0, 0, 0}, [MP_BODY] = {-1, 0, 0, 0}},
    [15] = {[MP_EYE_L] = {-7, 0, 0, 0}, [MP_EYE_R] = {-7, 0, 0, 0}, [MP_BODY] = {-1, 0, 0, 0}},
    [16] = {[MP_EYE_L] = {-7, 0, 0, 0}, [MP_EYE_R] = {-7, 0, 0, 0}, [MP_BODY] = {-1, 0, 0, 0}},
    [17] = {[MP_EYE_L] = {-7, 0, 0, 0}, [MP_EYE_R] = {-7, 0, 0, 0}, [MP_BODY] = {-1, 0, 0, 0}},
    [18] = {[MP_EYE_L] = {-5, 0, 0, 0}, [MP_EYE_R] = {-5, 0, 0, 0}, [MP_BODY] = {-1, 0, 0, 0}},
    [19] = {[MP_EYE_L] = {-2, 0, 0, 0}, [MP_EYE_R] = {-2, 0, 0, 0}},
    [23] = {[MP_EYE_L] = {0, 5, 0, -10}, [MP_EYE_R] = {0, 5, 0, -10}}, // blink
};

// Same 24-frame sweep as MA_LOOK at half amplitude (a hand-up ask reads
// more focused than a search), plus a small wobble on the raised hand
// (already up at rest, so this is just a little emphasis motion) and a
// steadying lift on the low hand. A separate table from MA_LOOK on
// purpose: the pose difference should be visible in source, not just in
// a runtime parameter.
static const part_delta_t ASK_FRAMES[24][MP_COUNT] = {
    [0] = {[MP_HAND_R] = {0, 0, 0, 0}, [MP_HAND_L] = {0, -3, 0, 0}, [MP_BODY] = {0, -2, 0, 0}},
    [1] = {[MP_HAND_R] = {0, -2, 0, 0},
           [MP_HAND_L] = {0, -3, 0, 0},
           [MP_BODY] = {0, -2, 0, 0},
           [MP_EYE_L] = {1, 0, 0, 0},
           [MP_EYE_R] = {1, 0, 0, 0}},
    [2] = {[MP_HAND_R] = {0, 0, 0, 0},
           [MP_HAND_L] = {0, -3, 0, 0},
           [MP_BODY] = {0, -2, 0, 0},
           [MP_EYE_L] = {2, 0, 0, 0},
           [MP_EYE_R] = {2, 0, 0, 0}},
    [3] = {[MP_HAND_R] = {0, 2, 0, 0},
           [MP_HAND_L] = {0, -3, 0, 0},
           [MP_BODY] = {0, -2, 0, 0},
           [MP_EYE_L] = {3, 0, 0, 0},
           [MP_EYE_R] = {3, 0, 0, 0}},
    [4] = {[MP_HAND_R] = {0, 0, 0, 0},
           [MP_HAND_L] = {0, -3, 0, 0},
           [MP_BODY] = {0, -2, 0, 0},
           [MP_EYE_L] = {4, 0, 0, 0},
           [MP_EYE_R] = {4, 0, 0, 0}},
    [5] = {[MP_HAND_R] = {0, -2, 0, 0},
           [MP_HAND_L] = {0, -3, 0, 0},
           [MP_BODY] = {0, -2, 0, 0},
           [MP_EYE_L] = {4, 0, 0, 0},
           [MP_EYE_R] = {4, 0, 0, 0}},
    [6] = {[MP_HAND_R] = {0, 0, 0, 0},
           [MP_HAND_L] = {0, -3, 0, 0},
           [MP_BODY] = {0, -2, 0, 0},
           [MP_EYE_L] = {4, 0, 0, 0},
           [MP_EYE_R] = {4, 0, 0, 0}},
    [7] = {[MP_HAND_R] = {0, 2, 0, 0},
           [MP_HAND_L] = {0, -3, 0, 0},
           [MP_BODY] = {0, -2, 0, 0},
           [MP_EYE_L] = {3, 0, 0, 0},
           [MP_EYE_R] = {3, 0, 0, 0}},
    [8] = {[MP_HAND_R] = {0, 0, 0, 0},
           [MP_HAND_L] = {0, -3, 0, 0},
           [MP_BODY] = {0, -2, 0, 0},
           [MP_EYE_L] = {1, 0, 0, 0},
           [MP_EYE_R] = {1, 0, 0, 0}},
    [9] = {[MP_HAND_R] = {0, -2, 0, 0}, [MP_HAND_L] = {0, -3, 0, 0}, [MP_BODY] = {0, -2, 0, 0}},
    [10] = {[MP_HAND_R] = {0, 0, 0, 0}, [MP_HAND_L] = {0, -3, 0, 0}, [MP_BODY] = {0, -2, 0, 0}},
    [11] = {[MP_HAND_R] = {0, 2, 0, 0},
            [MP_HAND_L] = {0, -3, 0, 0},
            [MP_BODY] = {0, -2, 0, 0},
            [MP_EYE_L] = {0, 5, 0, -10}, // blink
            [MP_EYE_R] = {0, 5, 0, -10}},
    [12] = {[MP_HAND_R] = {0, 0, 0, 0},
            [MP_HAND_L] = {0, -3, 0, 0},
            [MP_BODY] = {0, -2, 0, 0},
            [MP_EYE_L] = {-1, 0, 0, 0},
            [MP_EYE_R] = {-1, 0, 0, 0}},
    [13] = {[MP_HAND_R] = {0, -2, 0, 0},
            [MP_HAND_L] = {0, -3, 0, 0},
            [MP_BODY] = {0, -2, 0, 0},
            [MP_EYE_L] = {-2, 0, 0, 0},
            [MP_EYE_R] = {-2, 0, 0, 0}},
    [14] = {[MP_HAND_R] = {0, 0, 0, 0},
            [MP_HAND_L] = {0, -3, 0, 0},
            [MP_BODY] = {0, -2, 0, 0},
            [MP_EYE_L] = {-3, 0, 0, 0},
            [MP_EYE_R] = {-3, 0, 0, 0}},
    [15] = {[MP_HAND_R] = {0, 2, 0, 0},
            [MP_HAND_L] = {0, -3, 0, 0},
            [MP_BODY] = {0, -2, 0, 0},
            [MP_EYE_L] = {-4, 0, 0, 0},
            [MP_EYE_R] = {-4, 0, 0, 0}},
    [16] = {[MP_HAND_R] = {0, 0, 0, 0},
            [MP_HAND_L] = {0, -3, 0, 0},
            [MP_BODY] = {0, -2, 0, 0},
            [MP_EYE_L] = {-4, 0, 0, 0},
            [MP_EYE_R] = {-4, 0, 0, 0}},
    [17] = {[MP_HAND_R] = {0, -2, 0, 0},
            [MP_HAND_L] = {0, -3, 0, 0},
            [MP_BODY] = {0, -2, 0, 0},
            [MP_EYE_L] = {-4, 0, 0, 0},
            [MP_EYE_R] = {-4, 0, 0, 0}},
    [18] = {[MP_HAND_R] = {0, 0, 0, 0},
            [MP_HAND_L] = {0, -3, 0, 0},
            [MP_BODY] = {0, -2, 0, 0},
            [MP_EYE_L] = {-3, 0, 0, 0},
            [MP_EYE_R] = {-3, 0, 0, 0}},
    [19] = {[MP_HAND_R] = {0, 2, 0, 0},
            [MP_HAND_L] = {0, -3, 0, 0},
            [MP_BODY] = {0, -2, 0, 0},
            [MP_EYE_L] = {-1, 0, 0, 0},
            [MP_EYE_R] = {-1, 0, 0, 0}},
    [20] = {[MP_HAND_R] = {0, 0, 0, 0}, [MP_HAND_L] = {0, -3, 0, 0}, [MP_BODY] = {0, -2, 0, 0}},
    [21] = {[MP_HAND_R] = {0, -2, 0, 0}, [MP_HAND_L] = {0, -3, 0, 0}, [MP_BODY] = {0, -2, 0, 0}},
    [22] = {[MP_HAND_R] = {0, 0, 0, 0}, [MP_HAND_L] = {0, -3, 0, 0}, [MP_BODY] = {0, -2, 0, 0}},
    [23] = {[MP_HAND_R] = {0, 2, 0, 0},
            [MP_HAND_L] = {0, -3, 0, 0},
            [MP_BODY] = {0, -2, 0, 0},
            [MP_EYE_L] = {0, 5, 0, -10}, // blink
            [MP_EYE_R] = {0, 5, 0, -10}},
};

// Anticipation crouch (0-2) -> jump (3-5) -> stomp landing + confetti
// burst 1 (6) -> arms-up recovery (7-9) -> smaller hop (10-12) -> second
// landing + confetti burst 2 (13). "rig" dy applies uniformly to the
// body, both hands, all four legs, and the eyes; the shadow stays on the
// ground and only changes width.
static const int8_t CEL_RIG_DY[14] = {4, 6, 6, -14, -30, -22, 4, 1, 0, 0, -8, -16, -10, 3};
static const int8_t CEL_LEG_DH[14] = {-4, -6, -6, 4, 4, 2, -8, -3, 0, 0, 2, 4, 2, -6};
static const int8_t CEL_BODY_DH[14] = {-2, -4, -4, 2, 2, 0, -6, -2, 0, 0, 0, 2, 0, -4};
static const int8_t CEL_HAND_EXTRA[14] = {4, 6, 6, -12, -20, -20, -16, -16, -16, -16, -18, -20, -18, -16};
static const int8_t CEL_SHADOW_DW[14] = {8, 12, 12, -6, -24, -18, 16, 6, 0, 0, -8, -14, -8, 12};

static part_delta_t s_celebrate_frames[14][MP_COUNT]; // filled by build_celebrate_frames()

static void build_celebrate_frames(void)
{
    for (int f = 0; f < 14; f++) {
        int8_t rig = CEL_RIG_DY[f];
        part_delta_t *row = s_celebrate_frames[f];
        row[MP_HAND_L] = (part_delta_t){0, (int8_t)(rig + CEL_HAND_EXTRA[f]), 0, 0};
        row[MP_HAND_R] = (part_delta_t){0, (int8_t)(rig + CEL_HAND_EXTRA[f]), 0, 0};
        row[MP_LEG_1] = (part_delta_t){0, rig, 0, CEL_LEG_DH[f]};
        row[MP_LEG_2] = (part_delta_t){0, rig, 0, CEL_LEG_DH[f]};
        row[MP_LEG_3] = (part_delta_t){0, rig, 0, CEL_LEG_DH[f]};
        row[MP_LEG_4] = (part_delta_t){0, rig, 0, CEL_LEG_DH[f]};
        row[MP_BODY] = (part_delta_t){0, rig, 0, CEL_BODY_DH[f]};
        row[MP_EYE_L] = (part_delta_t){0, (int8_t)(rig + 2), 0, -5}; // grin
        row[MP_EYE_R] = (part_delta_t){0, (int8_t)(rig + 2), 0, -5};
        row[MP_SHADOW] = (part_delta_t){0, 0, CEL_SHADOW_DW[f], 0};
    }
}

// Only the already-raised right hand moves -- a bigger side-to-side
// swing than its usual small emphasis wobbles -- plus a small body nod
// and a held smiling squint.
static const part_delta_t WAVE_FRAMES[8][MP_COUNT] = {
    [0] = {[MP_EYE_L] = {0, 2, 0, -5}, [MP_EYE_R] = {0, 2, 0, -5}},
    [1] = {[MP_HAND_R] = {6, -2, 0, 0},
           [MP_BODY] = {0, -1, 0, 0},
           [MP_EYE_L] = {0, 2, 0, -5},
           [MP_EYE_R] = {0, 2, 0, -5}},
    [2] = {[MP_HAND_R] = {12, -4, 0, 0},
           [MP_BODY] = {0, -2, 0, 0},
           [MP_EYE_L] = {0, 2, 0, -5},
           [MP_EYE_R] = {0, 2, 0, -5}},
    [3] = {[MP_HAND_R] = {6, -2, 0, 0},
           [MP_BODY] = {0, -1, 0, 0},
           [MP_EYE_L] = {0, 2, 0, -5},
           [MP_EYE_R] = {0, 2, 0, -5}},
    [4] = {[MP_EYE_L] = {0, 2, 0, -5}, [MP_EYE_R] = {0, 2, 0, -5}},
    [5] = {[MP_HAND_R] = {6, -2, 0, 0},
           [MP_BODY] = {0, -1, 0, 0},
           [MP_EYE_L] = {0, 2, 0, -5},
           [MP_EYE_R] = {0, 2, 0, -5}},
    [6] = {[MP_HAND_R] = {12, -4, 0, 0},
           [MP_BODY] = {0, -2, 0, 0},
           [MP_EYE_L] = {0, 2, 0, -5},
           [MP_EYE_R] = {0, 2, 0, -5}},
    [7] = {[MP_HAND_R] = {6, -2, 0, 0},
           [MP_BODY] = {0, -1, 0, 0},
           [MP_EYE_L] = {0, 2, 0, -5},
           [MP_EYE_R] = {0, 2, 0, -5}},
};

// Gentle whole-rig breathing; eyes stay closed throughout. Slow (550ms a
// frame, 4.4s a cycle) on purpose -- this is the idle/no-session pose,
// meant to read as "resting", not "doing something".
static const int8_t SLEEP_RIG_DY[8] = {0, -1, -2, -3, -3, -2, -1, 0};
static const int8_t SLEEP_BODY_DH[8] = {0, 1, 1, 2, 2, 1, 1, 0};
static const int8_t SLEEP_SHADOW_DW[8] = {0, -2, -3, -4, -4, -3, -2, 0};

static part_delta_t s_sleep_frames[8][MP_COUNT]; // filled by build_sleep_frames()

static void build_sleep_frames(void)
{
    for (int f = 0; f < 8; f++) {
        int8_t rig = SLEEP_RIG_DY[f];
        part_delta_t *row = s_sleep_frames[f];
        row[MP_HAND_L] = (part_delta_t){0, rig, 0, 0};
        row[MP_HAND_R] = (part_delta_t){0, rig, 0, 0};
        row[MP_LEG_1] = (part_delta_t){0, rig, 0, 0};
        row[MP_LEG_2] = (part_delta_t){0, rig, 0, 0};
        row[MP_LEG_3] = (part_delta_t){0, rig, 0, 0};
        row[MP_LEG_4] = (part_delta_t){0, rig, 0, 0};
        row[MP_BODY] = (part_delta_t){0, rig, 0, SLEEP_BODY_DH[f]};
        row[MP_EYE_L] = (part_delta_t){0, (int8_t)(rig + 5), 0, -10};
        row[MP_EYE_R] = (part_delta_t){0, (int8_t)(rig + 5), 0, -10};
        row[MP_SHADOW] = (part_delta_t){0, 0, SLEEP_SHADOW_DW[f], 0};
    }
}

// Static poses -- no lv_anim at all, just one pose applied and held.
static const part_delta_t POSE_SAD[MP_COUNT] = {
    [MP_HAND_L] = {0, 8, 0, 0},
    [MP_HAND_R] = {0, 8, 0, 0}, // droops down from its usual raised rest
    [MP_BODY] = {0, 6, 0, -4},
    [MP_EYE_L] = {0, 3, 0, -8},
    [MP_EYE_R] = {0, 3, 0, -8},
    [MP_LEG_1] = {-3, 0, 0, 0},
    [MP_LEG_2] = {-3, 0, 0, 0},
    [MP_LEG_3] = {3, 0, 0, 0},
    [MP_LEG_4] = {3, 0, 0, 0},
    [MP_SHADOW] = {0, 0, 5, 0},
};

// Same droop as MA_SAD, with the body sunk further -- a session that's
// stopped responding reads as more discouraged than one that just failed.
static const part_delta_t POSE_SLUMP[MP_COUNT] = {
    [MP_HAND_L] = {0, 8, 0, 0},
    [MP_HAND_R] = {0, 8, 0, 0},
    [MP_BODY] = {0, 16, 0, -4},
    [MP_EYE_L] = {0, 3, 0, -8},
    [MP_EYE_R] = {0, 3, 0, -8},
    [MP_LEG_1] = {-3, 0, 0, 0},
    [MP_LEG_2] = {-3, 0, 0, 0},
    [MP_LEG_3] = {3, 0, 0, 0},
    [MP_LEG_4] = {3, 0, 0, 0},
    [MP_SHADOW] = {0, 0, 5, 0},
};

typedef struct {
    const part_delta_t *frames; // flattened [frame_count][MP_COUNT]
    uint8_t frame_count;
    uint16_t period_ms; // total cycle time
    uint8_t repeat;     // 0 = infinite, else N cycles then mascot_tick() settles it
} anim_def_t;

// Populated in mascot_init() once s_celebrate_frames/s_sleep_frames exist
// (they're computed, not literal tables, since they share a handful of
// per-frame scalars across many parts -- see build_celebrate_frames() and
// build_sleep_frames() above).
static anim_def_t s_anim_defs[10];

// ---- Confetti ----------------------------------------------------------
//
// Two staggered 5-particle bursts, computed per-frame rather than
// tabled -- no allocation, and the same 10 objects recycle on every DONE.

static const int8_t CF_VX[5] = {-30, -16, 0, 16, 30};       // px per half-step
static const int16_t CF_DY[8] = {0, -26, -46, -58, -62, -56, -40, -14};
static const uint8_t CF_LAUNCH[2] = {6, 13};
static const uint32_t CF_COLORS[5] = {0x22C55E, 0xFFB000, 0x22D3EE, 0xA855F7, 0xF97316};

// ---- State ---------------------------------------------------------

static lv_obj_t *s_parts[MP_COUNT];
static lv_obj_t *s_confetti[CONFETTI_COUNT];
static lv_obj_t *s_anchor; // stable lv_anim_delete identity for the phase clock

static int16_t s_cur_x[MP_COUNT], s_cur_y[MP_COUNT], s_cur_w[MP_COUNT], s_cur_h[MP_COUNT];
static int16_t s_cf_cur_x[CONFETTI_COUNT], s_cf_cur_y[CONFETTI_COUNT];

static mascot_anim_t s_anim = MA_NONE;
static bool s_first_set_anim = true;
static int s_origin_x = MASCOT_X;

static volatile bool s_celebrate_pending_settle = false;

static const int8_t DRIFT_STEPS[8] = {-14, -7, 0, 7, 14, 7, 0, -7};
#define DRIFT_PERIOD_US (60ULL * 1000000ULL)
static int s_drift_idx = 0;
static uint64_t s_drift_last_us = 0;

static void show_obj(lv_obj_t *obj, bool visible)
{
    if (visible) {
        lv_obj_remove_flag(obj, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
    }
}

static lv_obj_t *make_rect(lv_obj_t *parent, int w, int h, int radius, uint32_t color)
{
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(obj, w, h);
    lv_obj_set_style_radius(obj, radius, 0);
    lv_obj_set_style_bg_color(obj, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    return obj;
}

// Applies one part's delta from its rest pose. Deliberately does not use
// app_set_pos -- that calls lv_obj_update_layout() to read back the
// object's current width/height, a full layout pass this needs to avoid
// paying up to 11 times a frame. Width/height/position are computed
// directly from REST + delta instead, and each lv_obj_set_* call is
// skipped when the value hasn't actually changed (mascot.c's own version
// of status_ui.c's show() guard, just for geometry instead of visibility).
static void part_apply(int i, const part_delta_t *d)
{
    int w = REST[i].w + d->dw;
    int h = REST[i].h + d->dh;
    int cx = REST[i].cx + d->dx;
    int cy = REST[i].cy + d->dy;
    int x = s_origin_x + cx - w / 2;
    int y = MASCOT_GROUND_Y + cy - h / 2;

    if (w != s_cur_w[i] || h != s_cur_h[i]) {
        lv_obj_set_size(s_parts[i], w, h);
        s_cur_w[i] = (int16_t)w;
        s_cur_h[i] = (int16_t)h;
    }
    if (x != s_cur_x[i] || y != s_cur_y[i]) {
        lv_obj_set_pos(s_parts[i], x, y);
        s_cur_x[i] = (int16_t)x;
        s_cur_y[i] = (int16_t)y;
    }
}

static void apply_static_pose(const part_delta_t *row)
{
    for (int i = 0; i < MP_COUNT; i++) {
        if (i == MP_PROP) {
            continue; // prop only ever shows in MA_FIDDLE
        }
        part_apply(i, &row[i]);
    }
}

static void set_rig_visible(bool visible)
{
    for (int i = 0; i < MP_COUNT; i++) {
        if (i == MP_PROP) {
            continue;
        }
        show_obj(s_parts[i], visible);
    }
}

static void confetti_set_pos(int i, int x, int y)
{
    if (x != s_cf_cur_x[i] || y != s_cf_cur_y[i]) {
        lv_obj_set_pos(s_confetti[i], x - 3, y - 5); // 6x10 particle, centered
        s_cf_cur_x[i] = (int16_t)x;
        s_cf_cur_y[i] = (int16_t)y;
    }
}

static void hide_confetti_all(void)
{
    for (int i = 0; i < CONFETTI_COUNT; i++) {
        show_obj(s_confetti[i], false);
    }
}

static void confetti_apply(uint8_t f)
{
    for (int i = 0; i < CONFETTI_COUNT; i++) {
        int burst = i / 5;
        int k = i % 5;
        int t = ((int)f - (int)CF_LAUNCH[burst] + 14) % 14;
        if (t < 0) {
            t += 14;
        }
        if (t >= 8) {
            show_obj(s_confetti[i], false);
            continue;
        }
        show_obj(s_confetti[i], true);
        int x = 233 + (CF_VX[k] * t) / 2;
        int y = 210 + CF_DY[t];
        confetti_set_pos(i, x, y);
    }
}

static void celebrate_done_cb(lv_anim_t *a)
{
    (void)a;
    s_celebrate_pending_settle = true;
}

static void mascot_phase_cb(void *var, int32_t phase) // phase sweeps 0..1000
{
    (void)var;
    const anim_def_t *d = &s_anim_defs[s_anim];
    if (d->frames == NULL || d->frame_count == 0) {
        return;
    }
    uint8_t f = (uint8_t)((phase * d->frame_count) / 1001);
    if (f >= d->frame_count) {
        f = d->frame_count - 1;
    }
    const part_delta_t *row = d->frames + (size_t)f * MP_COUNT;
    for (int i = 0; i < MP_COUNT; i++) {
        if (i == MP_PROP && s_anim != MA_FIDDLE) {
            continue;
        }
        part_apply(i, &row[i]);
    }
    if (s_anim == MA_CELEBRATE) {
        confetti_apply(f);
    }
}

static void stop_phase(void)
{
    lv_anim_delete(s_anchor, mascot_phase_cb);
}

static void start_phase(const anim_def_t *d)
{
    stop_phase();
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, s_anchor);
    lv_anim_set_exec_cb(&a, mascot_phase_cb);
    lv_anim_set_values(&a, 0, 1000);
    lv_anim_set_time(&a, d->period_ms);
    lv_anim_set_path_cb(&a, lv_anim_path_linear);
    if (d->repeat == 0) {
        lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE);
    } else {
        lv_anim_set_repeat_count(&a, d->repeat);
        lv_anim_set_completed_cb(&a, celebrate_done_cb);
    }
    lv_anim_start(&a);
}

void mascot_init(lv_obj_t *parent)
{
    build_celebrate_frames();
    build_sleep_frames();

    s_anim_defs[MA_WALK] = (anim_def_t){&WALK_FRAMES[0][0], 8, 880, 0};
    s_anim_defs[MA_FIDDLE] = (anim_def_t){&FIDDLE_FRAMES[0][0], 6, 540, 0};
    s_anim_defs[MA_LOOK] = (anim_def_t){&LOOK_FRAMES[0][0], 24, 2160, 0};
    s_anim_defs[MA_ASK] = (anim_def_t){&ASK_FRAMES[0][0], 24, 1680, 0};
    s_anim_defs[MA_CELEBRATE] = (anim_def_t){&s_celebrate_frames[0][0], 14, 1400, 2};
    s_anim_defs[MA_WAVE] = (anim_def_t){&WAVE_FRAMES[0][0], 8, 960, 0};
    s_anim_defs[MA_SLEEP] = (anim_def_t){&s_sleep_frames[0][0], 8, 4400, 0};

    for (int i = 0; i < MP_COUNT; i++) {
        s_parts[i] = make_rect(parent, REST[i].w, REST[i].h, REST[i].radius, 0x000000);
        // Force the first part_apply() call to actually write, whatever
        // the computed pose happens to resolve to.
        s_cur_x[i] = s_cur_y[i] = s_cur_w[i] = s_cur_h[i] = INT16_MIN;
    }
    for (int i = 0; i < CONFETTI_COUNT; i++) {
        s_confetti[i] = make_rect(parent, 6, 10, 2, CF_COLORS[i % 5]);
        show_obj(s_confetti[i], false);
        s_cf_cur_x[i] = s_cf_cur_y[i] = INT16_MIN;
    }

    s_anchor = lv_obj_create(parent);
    lv_obj_remove_style_all(s_anchor);
    lv_obj_set_size(s_anchor, 0, 0);
    lv_obj_add_flag(s_anchor, LV_OBJ_FLAG_HIDDEN);

    mascot_set_palette(MP_NORMAL);
    mascot_set_accent(0xFFFFFF);

    static const part_delta_t ZERO_ROW[MP_COUNT] = {{0}};
    apply_static_pose(ZERO_ROW);
    set_rig_visible(false); // first real mascot_set_anim() call shows it
}

void mascot_set_anim(mascot_anim_t anim)
{
    if (!s_first_set_anim && anim == s_anim) {
        return; // already the running animation -- never restart mid-cycle
    }
    s_first_set_anim = false;

    bool was_park = (s_anim == MA_SLEEP || s_anim == MA_SLUMP);
    bool now_park = (anim == MA_SLEEP || anim == MA_SLUMP);
    s_anim = anim;

    stop_phase();
    hide_confetti_all();
    show_obj(s_parts[MP_PROP], false);

    if (!now_park) {
        s_origin_x = MASCOT_X;
    } else if (!was_park) {
        // Entering the burn-in-mitigated idle/stale poses fresh -- reset
        // the drift clock so it always starts centered.
        s_drift_idx = 0;
        s_drift_last_us = (uint64_t)esp_timer_get_time();
        s_origin_x = MASCOT_X;
    }

    switch (anim) {
    case MA_NONE:
        set_rig_visible(false);
        return;
    case MA_SAD:
        set_rig_visible(true);
        apply_static_pose(POSE_SAD);
        return;
    case MA_SLUMP:
        set_rig_visible(true);
        apply_static_pose(POSE_SLUMP);
        return;
    default:
        break;
    }

    set_rig_visible(true);
    show_obj(s_parts[MP_PROP], anim == MA_FIDDLE);
    start_phase(&s_anim_defs[anim]);
}

void mascot_set_palette(mascot_palette_t p)
{
    const palette_colors_t *c = &PALETTES[p];
    lv_obj_set_style_bg_color(s_parts[MP_SHADOW], lv_color_hex(c->shadow), 0);
    lv_obj_set_style_bg_color(s_parts[MP_BODY], lv_color_hex(c->body), 0);
    lv_obj_set_style_bg_color(s_parts[MP_HAND_L], lv_color_hex(c->body), 0);
    lv_obj_set_style_bg_color(s_parts[MP_HAND_R], lv_color_hex(c->body), 0);
    lv_obj_set_style_bg_color(s_parts[MP_LEG_1], lv_color_hex(c->body), 0);
    lv_obj_set_style_bg_color(s_parts[MP_LEG_2], lv_color_hex(c->body), 0);
    lv_obj_set_style_bg_color(s_parts[MP_LEG_3], lv_color_hex(c->body), 0);
    lv_obj_set_style_bg_color(s_parts[MP_LEG_4], lv_color_hex(c->body), 0);
    lv_obj_set_style_bg_color(s_parts[MP_EYE_L], lv_color_hex(c->eye), 0);
    lv_obj_set_style_bg_color(s_parts[MP_EYE_R], lv_color_hex(c->eye), 0);
}

void mascot_set_accent(uint32_t rgb)
{
    lv_obj_set_style_bg_color(s_parts[MP_PROP], lv_color_hex(rgb), 0);
}

int mascot_tick(void)
{
    if (s_celebrate_pending_settle) {
        s_celebrate_pending_settle = false;
        // Only settle into the pose if DONE is still on screen -- if the
        // state moved on before the two confetti cycles finished, the
        // next mascot_set_anim() call already tore this down.
        if (s_anim == MA_CELEBRATE) {
            apply_static_pose(s_celebrate_frames[9]); // arms-up grin, rig at rest
            hide_confetti_all();
        }
    }

    if (s_anim == MA_SLEEP || s_anim == MA_SLUMP) {
        uint64_t now = (uint64_t)esp_timer_get_time();
        if (now - s_drift_last_us >= DRIFT_PERIOD_US) {
            s_drift_last_us = now;
            s_drift_idx = (s_drift_idx + 1) % 8;
            int new_origin = MASCOT_X + DRIFT_STEPS[s_drift_idx];
            if (new_origin != s_origin_x) {
                s_origin_x = new_origin;
                // MA_SLEEP's own running phase clock will pick up the new
                // origin on its next tick (every ~33ms); MA_SLUMP has no
                // running animation, so it needs an explicit reapply.
                if (s_anim == MA_SLUMP) {
                    apply_static_pose(POSE_SLUMP);
                }
            }
        }
    }

    return s_origin_x - MASCOT_X;
}
