/*
 * SPDX-License-Identifier: MIT
 */

#include <stdbool.h>
#include <stdlib.h>

#include "roots.h"

#define W ROOTS_WIDTH
#define H ROOTS_HEIGHT
#define PI 3.14159265f

#define AXIS_X 5 // x of the depth axis
#define TICK 15  // pixels between the ticks of both rulers

// The soil surface is at y = r->soil, which depends on the kind of plant.
#define SEED_Y(r) ((r)->soil + 3) // y of the middle of the seed

// Roots stay inside this part of the sheet.
#define LEFT (AXIS_X + 3)
#define RIGHT (W - 4)
#define BOTTOM (H - 4)

// Levels of branching: main roots are level 0, their laterals 1 and the
// rootlets on those 2. Nothing branches from a rootlet.
#define MAX_LEVEL 2

// The most tubers that a plant can have underground.
#define MAX_LUMPS 8

// The most places remembered along the laterals on one side of a main root,
// and how many of those are kept for the one that is growing.
#define MAX_RAIL 56
#define OWN_RAIL 28

// How long a root takes to thicken, and a storage root to swell.
#define THICKEN 40
#define SWELL 60

// How one plant roots. Each kind of plant rolls these within its own ranges,
// so that two plants of a kind still differ.

// The plant needs only sine, cosine, |x| and copysign, so they are done here
// rather than with the C library's maths: some builds use Zephyr's minimal C
// library, which has none, and this way every build, and the host tests, draw
// exactly the same picture. The sine is a parabola with a correction, good to
// about 0.001, far finer than a pixel.
#define fabsf(x) __builtin_fabsf(x)
#define copysignf(x, y) __builtin_copysignf(x, y)

static float sine(float x) {
    // Bring x into [-PI, PI].
    const float turns = x / (2 * PI);
    x -= 2 * PI * (float)(int)(turns + (turns >= 0 ? 0.5f : -0.5f));
    const float y = 4 / PI * x - 4 / (PI * PI) * x * fabsf(x);
    return 0.225f * (y * fabsf(y) - y) + y;
}

static float cosine(float x) { return sine(x + PI / 2); }

struct habit {
    float wander;    // how much a root's curvature changes at each step
    float plumb;     // pull of main roots back to straight down; 1 is none
    float droop;     // the same for laterals
    float branching; // chance of a lateral at each step of a main root
    float fine;      // chance of a rootlet at each step of a lateral
    float spread;    // angle from a main root at which laterals leave it
    float reach;     // length of the longest laterals, in pixels
    float profile;   // how much shorter laterals get down the main root
    float taper;     // fraction of a root's length over which it thins
    float stout;     // half-width of a storage root, drawn in outline, or 0
    float subsoil;   // chance that a main root gets into the C horizon
    float nodule;    // chance of a nodule at a step of an upper lateral
    float splay;     // least angle from straight down of laterals kept apart
};

// A tuber, which roots go round and other tubers keep clear of.
struct lump {
    uint8_t x, y;       // its middle
    uint8_t wide, high; // how far it reaches to either side, and up and down
};

struct roots {
    uint32_t rng;   // for the plant above ground and the choices about it
    uint32_t under; // for the roots as they grow
    bool measuring; // whether this is only to find how tall the shoot is
    int top;        // the least y of anything, when measuring
    int soil;       // y of the soil surface
    int below_a;    // y where the A horizon ends
    int below_b;    // y where the C horizon begins: the same if there is no B
    int lumps;
    struct lump lump[MAX_LUMPS];
    float pinna;        // length of the longest side branches of a frond
    int teeth;          // leaves' edges are cut in every so many pixels, or 0
    float notch;        // how much of a leaf's width is left at a cut
    float tip_x, tip_y; // where the top of a jointed stem has got to
    float now;          // the time of the picture
    float last;         // the time at which the last part is full grown
    roots_plot_fn plot;
    void *arg;
    struct habit habit;
};

// xorshift32
static uint32_t next(struct roots *r) {
    r->rng ^= r->rng << 13;
    r->rng ^= r->rng >> 17;
    r->rng ^= r->rng << 5;
    return r->rng;
}

// C leaves the order in which a call's arguments are worked out to the
// compiler, so no call here takes two rolls among its arguments: the same seed
// would grow different plants with different compilers. Where a call needs
// several, they are rolled beforehand, one by one, the last argument first.

// A number from lo to hi. Rounding can make it hi itself, though rarely.
static float uniform(struct roots *r, float lo, float hi) {
    return lo + (hi - lo) * (float)(next(r) >> 8) / 16777216.0f;
}

// A whole number from lo to hi, both included.
static int between(struct roots *r, int lo, int hi) {
    return lo + (int)((next(r) >> 8) % (uint32_t)(hi - lo + 1));
}

static bool chance(struct roots *r, float p) { return uniform(r, 0, 1) < p; }

static float either_side(struct roots *r) { return chance(r, 0.5f) ? -1.0f : 1.0f; }

// Scrambles the seed, so that similar seeds still give different plants.
static uint32_t mix(uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352d;
    x ^= x >> 15;
    x *= 0x846ca68b;
    x ^= x >> 16;
    return x ? x : 1;
}

// Whether something that appears at time t is in the picture.
static bool due(const struct roots *r, float t) { return t <= r->now; }

// How far something has grown that begins at time t and takes `span` to reach
// its full size: 0 before it begins, then rising, fast at first and slowing,
// to 1 when it is full grown.
static float grown(struct roots *r, float t, float span) {
    if (t + span > r->last) {
        r->last = t + span;
    }
    const float age = (r->now - t) / span;
    return age <= 0 ? 0 : age >= 1 ? 1 : age * (2 - age);
}

static void plot(struct roots *r, int x, int y) {
    if (x >= 0 && x < W && y >= 0 && y < H) {
        r->plot(r->arg, x, y);
    }
}

// A line one to three pixels thick, which grows from (x0, y0) at time t0 to
// reach (x1, y1) at time t1, which is no earlier, at an even pace.
static void line(struct roots *r, float t0, float t1, int x0, int y0, int x1, int y1, int width) {
    if (t1 > r->last) {
        r->last = t1;
    }
    if (r->measuring) {
        r->top = y0 < r->top ? y0 : r->top;
        r->top = y1 < r->top ? y1 : r->top;
        return;
    }
    if (!due(r, t0)) {
        return;
    }
    const int dx = x1 > x0 ? x1 - x0 : x0 - x1;
    const int dy = y1 > y0 ? y0 - y1 : y1 - y0;
    const int sx = x0 < x1 ? 1 : -1;
    const int sy = y0 < y1 ? 1 : -1;
    const int lo = -((width - 1) / 2), hi = width / 2;
    const int steps = dx > -dy ? dx : -dy;
    // How many of its steps it has taken by now: all of them if it is done.
    const int taken = due(r, t1) ? steps : (int)((r->now - t0) / (t1 - t0) * steps);
    int err = dx + dy;
    for (int step = 0; step <= taken; step++) {
        for (int j = lo; j <= hi; j++) {
            for (int i = lo; i <= hi; i++) {
                plot(r, x0 + i, y0 + j);
            }
        }
        const int e2 = 2 * err;
        if (e2 >= dy) {
            err += dy;
            x0 += sx;
        }
        if (e2 <= dx) {
            err += dx;
            y0 += sy;
        }
    }
}

// The nearest whole number to v, which is more than -64.
static int nearest(float v) { return (int)(v + 64.5f) - 64; }

static void segment(struct roots *r, float t0, float t1, float x0, float y0, float x1, float y1,
                    int width) {
    line(r, t0, t1, nearest(x0), nearest(y0), nearest(x1), nearest(y1), width);
}

// Letters for the soil horizons, 3 pixels wide and 5 high, one row per entry.
static const uint8_t letter_a[] = {0x2, 0x5, 0x7, 0x5, 0x5};
static const uint8_t letter_b[] = {0x6, 0x5, 0x6, 0x5, 0x6};
static const uint8_t letter_c[] = {0x3, 0x4, 0x4, 0x4, 0x3};

// Marks a horizon whose top is at y `top`: a long tick on the depth axis,
// unless it is the soil surface, and its letter below that, moved down past
// any depth tick that it would run into.
static void label(struct roots *r, int top, const uint8_t rows[5]) {
    if (top > r->soil) {
        line(r, 0, 0, AXIS_X - 4, top, AXIS_X, top, 1);
    }
    int y = top + 6;
    const int tick = r->soil + TICK * ((y - r->soil + TICK - 2) / TICK);
    if (tick <= y + 5) {
        y = tick + 3;
    }
    if (!due(r, 0)) {
        return;
    }
    for (int row = 0; row < 5; row++) {
        for (int col = 0; col < 3; col++) {
            if (rows[row] & (0x4 >> col)) {
                plot(r, AXIS_X - 4 + col, y + row);
            }
        }
    }
}

// Half the width of an oval at dy above or below its middle, when it reaches
// rx to either side of its middle and ry above and below: the pixels whose
// middles are inside an ellipse half a pixel bigger each way.
static int span(int dy, int rx, int ry) {
    const int a = 2 * rx + 1, b = 2 * ry + 1;
    int half = 0;
    while (4 * (half + 1) * (half + 1) * b * b + 4 * dy * dy * a * a <= a * a * b * b) {
        half++;
    }
    return half;
}

// The outline of an oval reaching rx to either side of (x, y) and ry above and
// below, which appears at time t.
static void oval(struct roots *r, int x, int y, int rx, int ry, float t) {
    for (int dy = 0; dy <= ry; dy++) {
        // Each row runs in from its own half-width to just past the next's.
        const int half = span(dy, rx, ry), next = dy < ry ? span(dy + 1, rx, ry) + 1 : 0;
        const int from = next < half ? next : half;
        for (int side = -1; side <= 1; side += 2) {
            line(r, t, t, x + from, y + side * dy, x + half, y + side * dy, 1);
            line(r, t, t, x - from, y + side * dy, x - half, y + side * dy, 1);
        }
    }
}

// The lump that something `girth` across either side of (x, y) would touch.
static const struct lump *touching(const struct roots *r, float x, float y, float girth) {
    for (int i = 0; i < r->lumps; i++) {
        const struct lump *lump = &r->lump[i];
        const float dx = (x - lump->x) / (lump->wide + 1.5f + girth);
        const float dy = (y - lump->y) / (lump->high + 1.5f + girth);
        if (dx * dx + dy * dy < 1) {
            return lump;
        }
    }
    return 0;
}

// Notes a lump with its middle at (x, y), `wide` to either side and `high` up
// and down, when it is full grown.
static void lump(struct roots *r, int x, int y, int wide, int high) {
    if (r->lumps < MAX_LUMPS) {
        r->lump[r->lumps++] = (struct lump){x, y, wide, high};
    }
}

// The sheet: the soil surface with ruler ticks above it, and the depth axis
// with its own ticks. To the left of the axis, where no root goes, each soil
// horizon has its letter, and those below the first a longer tick where they
// begin.
static void sheet(struct roots *r) {
    line(r, 0, 0, AXIS_X, r->soil, W - 1, r->soil, 1);
    line(r, 0, 0, AXIS_X, r->soil, AXIS_X, H - 1, 1);
    for (int x = AXIS_X + TICK; x < W; x += TICK) {
        line(r, 0, 0, x, r->soil - 2, x, r->soil, 1);
    }
    for (int y = r->soil + TICK; y < H; y += TICK) {
        line(r, 0, 0, AXIS_X - 2, y, AXIS_X, y, 1);
    }
    label(r, r->soil, letter_a);
    if (r->below_b > r->below_a) {
        label(r, r->below_a, letter_b);
    }
    label(r, r->below_b, letter_c);
}

// The seed, just under the surface.
static void sow(struct roots *r, int x) {
    line(r, 0, 0, x - 1, SEED_Y(r) - 1, x, SEED_Y(r) - 1, 1);
    line(r, 0, 0, x - 2, SEED_Y(r), x + 1, SEED_Y(r), 1);
    line(r, 0, 0, x - 1, SEED_Y(r) + 1, x, SEED_Y(r) + 1, 1);
}

// Which horizon y is in: 0 for A, 1 for B and 2 for C.
static int zone_at(const struct roots *r, float y) { return (y > r->below_a) + (y > r->below_b); }

// Where the laterals to either side of a main root have been, for those that
// have to keep apart: `rails` places on each side, first those of the last
// few laterals, and then, from `mine`, those of the one that is growing, each
// with its rootlets and nodules. It is kept here and not on the stack, which
// it would deepen, so only one picture can be drawn at a time.
static uint8_t rail[2][MAX_RAIL][2];
static uint8_t rails[2], mine[2];

// Whether (x, y) is within two pixels of one of the last few laterals on a
// side of the main root, or of one of their rootlets or nodules.
static bool crowded(int side, float x, float y) {
    for (int i = 0; i < mine[side]; i++) {
        if (fabsf(x - rail[side][i][0]) < 2.5f && fabsf(y - rail[side][i][1]) < 2.5f) {
            return true;
        }
    }
    return false;
}

// Remembers that the lateral growing on a side of the main root has been at
// (x, y), if there is room to.
static void note(int side, int x, int y) {
    if (rails[side] < MAX_RAIL) {
        rail[side][rails[side]][0] = x;
        rail[side][rails[side]++][1] = y;
    }
}

// A root that starts at time t0 and grows one pixel per unit of time from
// (x, y) at angle ang (0 is straight down), branching as it goes, but not
// above the ground. Its curvature changes a little at each step, so it bends
// smoothly, as if drawn with a pen. It never grows upwards, it turns downwards
// near the sides of the sheet, and it stops at the edges of the part of the
// sheet kept for roots. It slides round any tuber in its way.
//
// It starts as a thread, and each part of it thickens with age, up to `width`
// pixels where the root starts and less further along. A storage root swells
// with age in the same way.
//
// The lower horizons are harder going. A root may not get into one at all: a
// lateral then bends away along the top of it and soon ends, unless laterals
// have to keep away from their main root, and any other root stops. In one, a
// root wanders less, runs straighter down and branches less, in the C horizon
// most of all.
//
// Under a habit with `splay`, no two roots ever meet, so that they enclose
// no soil. The main root is straighter than its laterals, and does not bend
// towards one that has just left it. A lateral keeps at least that angle from
// straight down, on its own side of the main root, and stops short of the
// laterals above it on that side. Its rootlets go straight down from the
// steep parts of its outer half; its nodules are on its inner half, clear of
// the main root and of its tip.
static void grow_root(struct roots *r, float x, float y, float ang, float length, int width,
                      int level, float t0) {
    const struct habit *h = &r->habit;
    const float step = level == 0 ? 3.0f : level == 1 ? 2.0f : 1.5f;
    const float pull = level == 0 ? h->plumb : h->droop;
    const int n = (int)(length / step);
    // Each root meets the horizons a little above or below their ticks, so
    // that they show as a change of texture and not as a line.
    const float shift = uniform(r, -5, 5);
    int zone = zone_at(r, y + shift);
    int end = n;
    bool turned = false;
    float curve = 0;
    float side = either_side(r);
    // The side on which a lateral that has to keep away from this root left
    // it at the last step, or 0.
    float left = 0;
    // The way a lateral leaves its main root, which it may have to keep to.
    const float away = copysignf(1, ang);
    // The step at which the last nodule formed, and where: it is drawn three
    // steps later. To begin with, one too long ago to be drawn.
    int nodule = -4, nodule_x = 0, nodule_y = 0;
    // Half the width of a storage root at (x, y), full grown and as it is
    // now. It starts with a shoulder.
    float girth = level == 0 ? h->stout * 0.6f : 0;
    float swollen = girth ? girth * grown(r, t0, SWELL) : 0;

    if (swollen >= 1) {
        segment(r, t0, t0, x - swollen, y, x + swollen, y, 1);
    }
    for (int i = 0; i < end; i++) {
        // A main root whose laterals have to keep away from it is straighter
        // than they are.
        const float steady = h->splay && level == 0 ? 0.4f : 1;
        curve = 0.6f * curve + uniform(r, -h->wander, h->wander) * (1 - 0.3f * zone) * steady;
        ang = (ang + curve) * pull * (1 - 0.075f * zone);
        if ((x < LEFT + 6 && ang < 0) || (x > RIGHT - 6 && ang > 0)) {
            ang *= 0.7f;
        }
        if (level == 1 && ang * away < h->splay) {
            // Not back towards its main root, with which it would make a loop.
            ang = away * h->splay;
        }
        if (turned) {
            ang += (copysignf(1.5f, ang) - ang) * 0.5f;
        }
        if (fabsf(ang) > 1.5f) {
            ang = copysignf(1.5f, ang);
        }
        if (ang * left > 0) {
            // Not towards the lateral that has just left, under which it
            // would close a pixel or two in.
            ang = 0;
        }
        left = 0;
        float nx = x + step * sine(ang);
        float ny = y + step * cosine(ang);

        const int next = zone_at(r, ny + shift);
        const float entry = next == 2 ? h->subsoil : (1 + h->subsoil) / 2;
        if (next > zone && !turned && !chance(r, level ? entry / 2 : entry)) {
            if (level != 1 || h->splay) {
                return;
            }
            turned = true;
            end = i + between(r, 3, 5);
        } else if (!turned) {
            zone = next;
        }
        // Turn aside, a little at a time, from a lump in the way.
        const float across = girth + (width - 1) * 0.5f;
        for (int turns = 0;; turns++) {
            const struct lump *lump = touching(r, nx, ny, across);
            if (!lump) {
                lump = touching(r, (x + nx) / 2, (y + ny) / 2, across);
            }
            if (!lump) {
                break;
            }
            if (turns == 6) {
                return;
            }
            ang += x < lump->x ? -0.3f : 0.3f;
            nx = x + step * sine(ang);
            ny = y + step * cosine(ang);
        }
        if (nx < LEFT || nx > RIGHT || ny > BOTTOM || ny < y) {
            return;
        }
        // A lateral that has to keep apart stops short of the one above it.
        const int flank = away > 0;
        if (level && h->splay) {
            if (crowded(flank, nx, ny)) {
                return;
            }
            note(flank, nearest(nx), nearest(ny));
        }

        // `thick` is 1 where the root starts and 0 once it has thinned out.
        const float done = (i + 1) / (float)n;
        const float thick = done < h->taper ? 1 - done / h->taper : 0;
        const float t = t0 + (i + 1) * step;
        const float new_girth = level == 0 ? h->stout * thick * (2 - thick) : 0;
        const float new_swollen = new_girth ? new_girth * grown(r, t, SWELL) : 0;
        if (swollen >= 1 || new_swollen >= 1) {
            // Both sides at once, so that the outline is always closed.
            segment(r, t - step, t - step, x - swollen, y, nx - new_swollen, ny, 1);
            segment(r, t - step, t - step, x + swollen, y, nx + new_swollen, ny, 1);
        } else {
            const float more = (width - 1) * thick;
            segment(r, t - step, t, x, y, nx, ny,
                    more ? 1 + (int)(more * grown(r, t - step, THICKEN) + 0.5f) : 1);
        }
        x = nx;
        y = ny;
        girth = new_girth >= 1 ? new_girth : 0;
        swollen = new_swollen;
        // A nodule forms later, on the first half of an upper lateral: a dot
        // two pixels square on the underside of the root. It is only drawn
        // once the root has got three steps past it, so that it never sits
        // at the tip.
        if (i == nodule + 3) {
            line(r, t + 60, t + 60, nodule_x, nodule_y + 1, nodule_x, nodule_y + 1, 2);
            if (h->splay) {
                // The lateral below keeps clear of it, too.
                note(flank, nodule_x, nodule_y + 2);
            }
        }
        if (level == 1 && h->nodule && y < r->soil + 34 && i > 1 && i * 2 < n && i >= nodule + 3 &&
            chance(r, h->nodule)) {
            nodule = i;
            nodule_x = nearest(x);
            nodule_y = nearest(y);
        }

        // The A horizon is where roots branch most.
        const float branching = (level == 0 ? h->branching : h->fine) * (1.2f - 0.45f * zone);
        if (level >= MAX_LEVEL || i == 0 || turned || y < r->soil + 3 || !chance(r, branching)) {
            continue;
        }
        // Laterals that have to keep apart have rootlets only on their outer
        // halves, clear of the nodules, and those well spaced, short of the
        // tip, and where the lateral is steep: under one nearer level they
        // would look like the teeth of a comb.
        if (level && h->splay && (i * 2 < n || i % 2 || i > n - 3 || fabsf(ang) > 0.9f)) {
            continue;
        }
        // Branches come off alternate sides, mostly, or always if laterals
        // have to keep away from their main root: laterals at an angle to
        // their main root, and rootlets hanging down from their lateral.
        side = h->splay || chance(r, 0.8f) ? -side : side;
        if (level == 0) {
            // A lateral on a storage root waits until that has swelled out to
            // where the lateral begins.
            // Laterals that have to keep away from their main root leave it
            // at an angle from straight down, whichever way it is going,
            // which is steeper the lower they are, more or less, and their
            // lengths differ more than other laterals' do.
            const float child =
                h->reach * (1 - h->profile * done) * uniform(r, h->splay ? 0.4f : 0.6f, 1);
            const float lean = h->splay ? 1.15f - 0.3f * done + uniform(r, -0.15f, 0.15f)
                                        : uniform(r, 0.85f, 1.15f);
            grow_root(r, x + side * girth, y, (h->splay ? 0 : ang) + side * h->spread * lean, child,
                      1, level + 1, girth ? t + SWELL : t);
            if (h->splay) {
                left = side;
                // What was noted of this lateral joins the last few on its
                // side, the oldest of which make room for the next.
                uint8_t (*const past)[2] = rail[side > 0];
                const int drop = rails[side > 0] - (MAX_RAIL - OWN_RAIL);
                for (int k = drop; drop > 0 && k < rails[side > 0]; k++) {
                    past[k - drop][0] = past[k][0];
                    past[k - drop][1] = past[k][1];
                }
                rails[side > 0] -= drop > 0 ? drop : 0;
                mine[side > 0] = rails[side > 0];
            }
        } else if (h->splay) {
            // A short rootlet, straight down, which cannot close a loop with
            // its lateral, as far as it can go and keep apart from the
            // lateral above.
            const int px = nearest(x), py = nearest(y);
            int length = 0;
            for (int most = between(r, 2, 6); length < most; length++) {
                if (py + length + 1 > BOTTOM || crowded(flank, px, py + length + 1)) {
                    break;
                }
                // Every other pixel of it is enough to keep others away.
                if (length % 2) {
                    note(flank, px, py + length + 1);
                }
            }
            if (length) {
                line(r, t, t + length, px, py + 1, px, py + length, 1);
            }
        } else {
            const float span = uniform(r, 3, 9);
            const float turn = 0.4f * ang + side * uniform(r, 0.2f, 0.7f);
            grow_root(r, x, y, turn, span, 1, level + 1, t);
        }
    }
}

// A root and all that branches from it, as above. Roots have random numbers
// of their own, so that the shoot comes out the same whatever they do, and
// are left out when only the shoot is being measured.
static void root(struct roots *r, float x, float y, float ang, float length, int width, int level,
                 float t0) {
    if (r->measuring) {
        return;
    }
    const uint32_t above = r->rng;
    r->rng = r->under;
    // No laterals of this root have been anywhere yet.
    rails[0] = rails[1] = mine[0] = mine[1] = 0;
    grow_root(r, x, y, ang, length, width, level, t0);
    r->under = r->rng;
    r->rng = above;
}

// Turns the direction (*ux, *uy) by a small angle, clockwise on the sheet.
static void turn(float *ux, float *uy, float by) {
    const float x = *ux * (1 - by * by / 2) - *uy * by;
    *uy = *uy * (1 - by * by / 2) + *ux * by;
    *ux = x;
}

// A stem or grass blade growing up from (*x, *y) at angle *ang (0 is straight
// up), turning by bend at each pixel, one pixel per 1.5 units of time from t0.
// Leaves the tip in *x and *y and its direction in *ang, and returns the time
// it gets there. Its lower third thickens with age to `width` pixels. A frond
// has side branches along the part of it beyond `bare`, which grow out to
// r->pinna long at most, less towards the tip; a bare of 1 leaves a plain
// stem.
static float stalk(struct roots *r, float *x, float *y, float *ang, float bend, int length,
                   int width, float bare, float t0) {
    float ux = sine(*ang), uy = -cosine(*ang);
    float t = t0;
    for (int i = 0; i < length; i++) {
        const float by = bend + uniform(r, -0.05f, 0.05f);
        *ang += by;
        turn(&ux, &uy, by);
        const float nx = *x + ux, ny = *y + uy;
        const bool base = width > 1 && i < length / 3;
        segment(r, t, t + 1.5f, *x, *y, nx, ny,
                base ? 1 + (int)((width - 1) * grown(r, t, THICKEN) + 0.5f) : 1);
        t += 1.5f;
        *x = nx;
        *y = ny;

        const float done = (i + 1) / (float)length;
        if (done > bare && i % 2 == 0) {
            // The branches leave at 1.1 radians to either side.
            const float branch = r->pinna * (0.3f + 0.7f * (1 - done)) * grown(r, t, 12);
            for (int side = -1; side <= 1 && branch > 0; side += 2) {
                segment(r, t, t, nx, ny, nx + branch * (0.454f * ux - side * 0.891f * uy),
                        ny + branch * (0.454f * uy + side * 0.891f * ux), 1);
            }
        }
    }
    return t;
}

// A leaf from (x, y) at angle ang (0 is straight up), its midrib turning by
// bend at each pixel: the closed outline of a blade up to `width` pixels
// either side of the midrib, and the first three quarters of the midrib too
// if the blade is wide enough to show it, wider if it has teeth. The blade is
// widest halfway along for a tip of 0, nearer the tip as that rises to 1 and
// nearer the stem as it falls to -1. If leaves are toothed, it is cut in
// towards the midrib at every r->teeth pixels. It opens at time t0 and grows
// from nothing to `length` pixels long, keeping its shape.
static void leaf(struct roots *r, float x, float y, float ang, float bend, int length, float width,
                 float tip, float t0) {
    const float size = grown(r, t0, 2 * length + 6);
    const int now = (int)(length * size + 0.5f);
    float ux = sine(ang), uy = -cosine(ang);
    float lx = x, ly = y, rx = x, ry = y;
    for (int i = 1; i <= now; i++) {
        turn(&ux, &uy, bend * length / now);
        const float nx = x + ux, ny = y + uy;
        // How far along the blade this is, moved towards its widest part.
        const float done = i / (float)now, along = done + tip * (done * done - done);
        const float cut = r->teeth && i % r->teeth == 0 ? r->notch : 1;
        const float half = cut * size * width * 4 * along * (1 - along);
        segment(r, t0, t0, lx, ly, nx + half * uy, ny - half * ux, 1);
        segment(r, t0, t0, rx, ry, nx - half * uy, ny + half * ux, 1);
        if (size * width >= (r->teeth ? 3.3f : 2.5f) && i * 4 <= now * 3) {
            segment(r, t0, t0, x, y, nx, ny, 1);
        }
        lx = nx + half * uy;
        ly = ny - half * ux;
        rx = nx - half * uy;
        ry = ny + half * ux;
        x = nx;
        y = ny;
    }
}

// How far down from the seed there is room for roots.
static float room(const struct roots *r) { return BOTTOM - SEED_Y(r) - 1; }

// A tuft of `count` main roots from (x, y), their starts spread `across`
// pixels to either side of it and their directions by up to `fan`, the outer
// ones shorter, each up to `depth` long, one every 3 units of time from t0.
static void tuft(struct roots *r, float x, float y, int count, float across, float fan, float depth,
                 float t0) {
    for (int i = 0; i < count; i++) {
        const float f = i / (float)(count - 1) * 2 - 1;
        const float reach = depth * uniform(r, 0.6f, 1) * (1 - 0.3f * fabsf(f));
        root(r, x + f * across, y, f * fan + uniform(r, -0.08f, 0.08f), reach, 1, 0, t0 + i * 3);
    }
}

// One straight joint of a stem, `length` pixels from (*x, *y) at angle ang (0
// is straight up), growing one pixel per 1.5 units of time from t and
// thickening with age to `width` pixels. Leaves its top in *x and *y, and
// the last pixel that it has got to by now in r->tip_x and r->tip_y, and
// returns the time it is done.
static float joint(struct roots *r, float *x, float *y, float ang, int length, int width, float t) {
    const float nx = *x + length * sine(ang), ny = *y - length * cosine(ang);
    const float done = t + length * 1.5f;
    segment(r, t, done, *x, *y, nx, ny, 1 + (int)((width - 1) * grown(r, t, THICKEN) + 0.5f));
    if (due(r, t)) {
        // As line() counts the steps that it has taken.
        const int dx = nearest(nx) - nearest(*x), dy = nearest(ny) - nearest(*y);
        const int steps = abs(dx) > abs(dy) ? abs(dx) : abs(dy);
        const int taken = due(r, done) ? steps : (int)((r->now - t) / (done - t) * steps);
        r->tip_x = nearest(*x) + (steps ? (float)dx * taken / steps : 0);
        r->tip_y = nearest(*y) + (steps ? (float)dy * taken / steps : 0);
    }
    *x = nx;
    *y = ny;
    return done;
}

// A single pixel.
static void dot(struct roots *r, float t, int x, int y) { line(r, t, t, x, y, x, y, 1); }

// The habit of a plant with a taproot that goes on into the C horizon, and
// laterals with rootlets to both sides of it.
static void taprooted(struct roots *r) {
    struct habit *h = &r->habit;
    h->wander = uniform(r, 0.03f, 0.16f);
    h->plumb = uniform(r, 0.75f, 0.9f);
    h->droop = uniform(r, 0.9f, 0.975f);
    h->branching = uniform(r, 0.4f, 0.75f);
    h->fine = uniform(r, 0.1f, 0.35f);
    h->spread = uniform(r, 0.9f, 1.45f);
    h->reach = uniform(r, 14, 30);
    h->profile = uniform(r, -0.3f, 0.9f);
    h->taper = uniform(r, 0.3f, 0.9f);
    h->subsoil = 1;
}

// The habit of a plant with a long, thick taproot that has few laterals, and
// those short.
static void deep_rooted(struct roots *r) {
    struct habit *h = &r->habit;
    h->wander = uniform(r, 0.02f, 0.07f);
    h->plumb = uniform(r, 0.75f, 0.85f);
    h->droop = uniform(r, 0.9f, 0.97f);
    h->branching = uniform(r, 0.15f, 0.35f);
    h->fine = uniform(r, 0, 0.2f);
    h->spread = uniform(r, 1.0f, 1.4f);
    h->reach = uniform(r, 5, 11);
    h->profile = uniform(r, 0, 0.5f);
    h->taper = uniform(r, 0.7f, 1);
    h->subsoil = 1;
}

// The habit of a plant with fine main roots of much the same size, with short
// laterals, few of which get into the C horizon.
static void fibrous(struct roots *r) {
    struct habit *h = &r->habit;
    h->wander = uniform(r, 0.02f, 0.09f);
    h->plumb = uniform(r, 0.86f, 0.95f);
    h->droop = 0.9f;
    h->branching = uniform(r, 0.05f, 0.28f);
    h->spread = uniform(r, 0.7f, 1.3f);
    h->reach = uniform(r, 4, 11);
    h->profile = uniform(r, -0.5f, 0.5f);
    h->taper = 0.5f;
    h->subsoil = uniform(r, 0.15f, 0.5f);
}

// Taprooted herbs, and a tree.

// A leaf of a bean: three leaflets at the end of a stalk from (x, y) at angle
// ang (0 is straight up), which starts to grow at time t.
static void trifoliate(struct roots *r, float x, float y, float ang, float t) {
    const float opens = stalk(r, &x, &y, &ang, 0, between(r, 6, 7), 1, 1, t);
    for (int leaflet = -1; leaflet <= 1; leaflet++) {
        leaf(r, x, y, ang + leaflet * 0.9f, 0, between(r, 8, 10), 2.4f, -0.4f, opens);
    }
}

// A pod of a bean, on a stalk `reach` pixels out to one side of (x, y), which
// droops the more the longer it is and starts to grow at time t: at its end
// a flower of two petals, and then the pod that takes its place, hanging down
// for `length` pixels, or as far as it can and stay clear of the ground.
static void pod(struct roots *r, float x, float y, float side, int reach, int length, float t) {
    float out = side * (1.6f + 0.04f * reach);
    const float flowers = stalk(r, &x, &y, &out, 0, reach, 1, 1, t);
    const float petal = 3 * (1 - grown(r, flowers + 24, 8));
    for (int which = -1; which <= 1 && petal > 1; which += 2) {
        leaf(r, x, y, side * 1.2f + which * 0.6f, 0, nearest(petal), 1.3f, 0, flowers);
    }
    const int room = r->soil - 2 - nearest(y);
    leaf(r, x, y, side * 3.05f, -side * 0.04f, length < room ? length : room, 1.5f, 0,
         flowers + 24);
}

// A bush bean, from seed to bearing. A taproot with laterals that spread
// away from it, on the upper ones of which a few nodules form in time. The
// stem comes up in a hook, carrying the two halves of the seed, thick and
// curved like kidneys, and straightens; the halves open, and a pair of
// heart-shaped leaves opens above them. The halves shrivel and drop. The stem
// goes on, with three leaves of three leaflets, one to a joint on alternate
// sides and the last at its top. Then the first pair of leaves
// withers away too, and into the space left under the others two or three
// long pods hang from the stem, each where a flower was.
static void bean(struct roots *r) {
    // Its taproot is straight, and it has many laterals, which waver, leave
    // it on alternate sides, hardly droop, and keep away from it and from
    // each other, with a few short rootlets, so that the roots never meet and
    // make loops.
    taprooted(r);
    r->habit.wander = uniform(r, 0.06f, 0.14f);
    r->habit.plumb = 0.7f;
    r->habit.droop = 0.995f;
    r->habit.branching = uniform(r, 0.7f, 1);
    r->habit.spread = uniform(r, 0.9f, 1.1f);
    r->habit.fine = uniform(r, 0.5f, 0.9f);
    r->habit.reach = uniform(r, 20, 32);
    r->habit.profile = uniform(r, 0.1f, 0.6f);
    r->habit.nodule = 0.3f;
    r->habit.splay = 0.75f;

    float x = between(r, 28, 40), y = r->soil + 1, ang = 0;
    sow(r, x);
    const int thick = between(r, 2, 3);
    const float taproot = uniform(r, 0.57f, 0.96f) * room(r);
    root(r, x, SEED_Y(r) + 1, uniform(r, -0.15f, 0.15f), taproot, thick, 0, 1);

    // The first of the stem: as it is now, hooked over at its tip until it
    // straightens, and as it will be, which is where the rest grows from.
    const int tall = between(r, 6, 8), hook = either_side(r);
    const float straight = grown(r, 10, 24);
    const int now = !due(r, 4) ? 0 : due(r, 4 + tall * 1.5f) ? tall : (int)((r->now - 4) / 1.5f);
    float hx = x, hy = y, hux = 0, huy = -1, tip = 0, ux = 0, uy = -1;
    for (int i = 0; i < tall; i++) {
        const float by = uniform(r, -0.04f, 0.04f);
        ang += by;
        turn(&ux, &uy, by);
        x += ux;
        y += uy;
        if (i < now) {
            const float over = i >= now - 4 ? hook * (1 - straight) * 0.7f : 0;
            tip += by + over;
            turn(&hux, &huy, by + over);
            segment(r, 4, 4, hx, hy, hx + hux, hy + huy, 1 + (int)(grown(r, 4, THICKEN) + 0.5f));
            hx += hux;
            hy += huy;
        }
    }
    // The halves of the seed, at its tip: closed at first, then open, then
    // shrivelling away.
    const float open = 0.25f + 1.5f * grown(r, 22, 20);
    const int half = nearest(between(r, 6, 7) * (1 - grown(r, 70, 16)));
    for (int side = -1; side <= 1 && half > 2 && now; side += 2) {
        leaf(r, hx, hy, tip + side * open, -side * 0.1f, half, 2.4f, 0, 4);
    }

    // The first true leaves, a pair, on the next of the stem. They wither
    // once the leaves above them are out.
    const int rise = between(r, 7, 8);
    float t = stalk(r, &x, &y, &ang, uniform(r, -0.02f, 0.02f), rise, 1, 1, 36);
    const int length = between(r, 10, 13);
    const float width = uniform(r, 3.2f, 4), spread = uniform(r, 0.9f, 1.2f);
    const float left = 1 - grown(r, t + 64, 24);
    for (int side = -1; side <= 1 && length * left > 3; side += 2) {
        leaf(r, x, y, ang + side * spread, side * 0.04f, nearest(length * left), width * left,
             -0.8f, t);
    }
    // The other leaves, and the pods: one to each side of the stem at the
    // first joint, which hang down to where the first leaves were, and maybe
    // a third from the joint above, further out.
    const float first = either_side(r);
    for (int i = 0; i < 3; i++) {
        const float side = i % 2 ? -first : first;
        const int joint = i == 0 ? between(r, 6, 8) : i == 1 ? between(r, 7, 8) : between(r, 5, 6);
        t = stalk(r, &x, &y, &ang, side * 0.02f, joint, 1, 1, t + 8);
        trifoliate(r, x, y, i == 2 ? ang : ang + side * uniform(r, 0.7f, 0.9f), t);
        if (i == 0) {
            int span = between(r, 15, 19), reach = between(r, 4, 5);
            pod(r, x, y, side, reach, span, t + 40);
            span = between(r, 13, 17);
            reach = between(r, 3, 4);
            pod(r, x, y, -side, reach, span, t + 50);
        } else if (i == 1 && chance(r, 0.6f)) {
            const int span = between(r, 15, 18), reach = between(r, 9, 10);
            pod(r, x, y, side, reach, span, t + 50);
        }
    }
}

// An oak seedling. The acorn, which is there from the start, lies just under
// the surface: a nut in outline, split along its middle, with a dark cup on
// its blunt end. From its pointed end a strong taproot goes deep, and a short
// woody stem comes up with two or three leaves with wavy lobes.
static void oak(struct roots *r) {
    deep_rooted(r);

    const int side = either_side(r), nut = between(r, 30, 38), deep = SEED_Y(r);
    oval(r, nut, deep, 3, 2, 0);
    line(r, 0, 0, nut - side * 4, deep, nut - side, deep, 1);
    line(r, 0, 0, nut - side, deep - 1, nut - side, deep + 1, 1);
    line(r, 0, 0, nut + side, deep, nut + side * 3, deep, 1);
    const float reach = uniform(r, 0.7f, 0.97f) * room(r);
    root(r, nut + side * 3, deep + 1, uniform(r, -0.08f, 0.08f), reach, 3, 0, 1);

    float x = nut + side * 3, y = deep - 1, ang = 0;
    const int rise = between(r, 12, 16);
    float t = stalk(r, &x, &y, &ang, uniform(r, -0.02f, 0.02f), rise, 2, 1, 6);
    r->teeth = 4;
    r->notch = 0.6f;
    const int length = between(r, 16, 20);
    const float width = uniform(r, 4.2f, 5);
    for (int leaves = between(r, 2, 3), i = 0; i < leaves; i++) {
        const float out = i == 2 ? 0 : (i ? -side : side) * uniform(r, 0.9f, 1.2f);
        leaf(r, x, y, ang + out, out * 0.02f, length - 2 * i, width, 0.4f, t + i * 10);
        if (i == 0) {
            t = stalk(r, &x, &y, &ang, 0, between(r, 2, 4), 1, 1, t + 6);
        }
    }
}

// How far along one axis a line has got after `steps` pixels in a direction
// whose part along this axis is d and whose longer part is `longer`.
static int along(int steps, int d, int longer) {
    return (steps * d + (d > 0 ? longer / 2 : -(longer / 2))) / longer;
}

// A sunflower: a tall, thick stem in joints, with a big leaf at each on
// alternate sides, nodding a little at the top. A bud rides up on the tip of
// the stem, and once that is full grown opens into the head: a round disc of
// seeds ringed with sixteen rays. Below, a strong taproot. The soil is low on
// the sheet to leave room.
static void sunflower(struct roots *r) {
    taprooted(r);

    float x = between(r, 28, 40), y = r->soil + 1, ang = uniform(r, -0.04f, 0.04f);
    sow(r, x);
    const float reach = uniform(r, 0.6f, 0.95f) * room(r);
    root(r, x, SEED_Y(r) + 1, uniform(r, -0.1f, 0.1f), reach, 3, 0, 1);

    const int joints = between(r, 4, 5);
    const int length = between(r, 11, 15);
    const float width = uniform(r, 3, 3.8f);
    float side = either_side(r);
    float t = 6;
    for (int i = 0; i < joints; i++) {
        t = joint(r, &x, &y, ang, between(r, 8, 9), i < 2 ? 3 : 2, t);
        if (i < joints - 1) {
            leaf(r, x, y, ang + side * uniform(r, 1.0f, 1.3f), side * 0.03f, length - i, width,
                 -0.5f, t);
            side = -side;
            ang += i == joints - 2 ? uniform(r, -0.3f, 0.3f) : uniform(r, -0.05f, 0.05f);
        }
    }

    // The head, on the tip of the stem: its disc, a seed in every other place
    // inside it, and the rays, which lie along the eight compass directions
    // and the eight between.
    const int disc = 1 + (int)(between(r, 3, 4) * grown(r, t, 30) + 0.5f);
    const int head_x = nearest(r->tip_x), head_y = nearest(r->tip_y) - disc - 1;
    oval(r, head_x, head_y, disc, disc, 6);
    for (int dy = 1 - disc; dy < disc; dy++) {
        for (int dx = 1 - disc; dx < disc; dx++) {
            if (((dx + dy) & 1) == 0 && abs(dx) < span(dy, disc, disc)) {
                dot(r, 6, head_x + dx, head_y + dy);
            }
        }
    }
    for (int i = 0; i < 16 && disc > 2; i++) {
        const int longer = 1 + i % 2;
        int dx = i % 4 == 0 ? 0 : i % 4 == 3 ? 2 : 1, dy = i % 4 == 1 ? -2 : -1;
        for (int turns = i / 4; turns > 0; turns--) {
            const int old = dx;
            dx = -dy;
            dy = old;
        }
        // A ray starts at the first pixel out along its direction that is
        // not in the disc, so that it touches it, and goes on from there.
        int steps = 0, x0, y0;
        do {
            steps++;
            x0 = along(steps, dx, longer);
            y0 = along(steps, dy, longer);
        } while (abs(y0) <= disc && abs(x0) <= span(abs(y0), disc, disc));
        line(r, 6, 6, head_x + x0, head_y + y0, head_x + along(steps + disc - 2, dx, longer),
             head_y + along(steps + disc - 2, dy, longer), 1);
    }
}

// A dandelion: a long, thick taproot with few laterals, under a flat rosette
// of leaves with toothed edges and a thin stalk on which the clock swells: a
// ball of seeds drawn as rings of dots round the tip of the stalk, some of
// which may then blow away.
static void dandelion(struct roots *r) {
    deep_rooted(r);

    float x = between(r, 28, 40), y = r->soil + 1, ang = 0;
    sow(r, x);
    const float reach = uniform(r, 0.6f, 0.95f) * room(r);
    root(r, x, SEED_Y(r) + 1, uniform(r, -0.08f, 0.08f), reach, 3, 0, 1);

    float t = stalk(r, &x, &y, &ang, 0, 4, 2, 1, 6);
    r->teeth = 4;
    r->notch = 0.4f;
    const int length = between(r, 18, 24);
    const float width = uniform(r, 2.6f, 3.2f);
    for (int i = between(r, 2, 4) - 1; i >= 0; i--) {
        const int side = i % 2 ? -1 : 1, rank = i / 2;
        const float out = 1.5f - 0.55f * rank + uniform(r, -0.08f, 0.08f);
        leaf(r, x, y, side * out, -side * 0.015f, length - 8 * rank, width, 0.5f, t + i * 6);
    }

    ang = uniform(r, -0.15f, 0.15f);
    t = stalk(r, &x, &y, &ang, -ang * 0.03f, between(r, 27, 33), 1, 1, t + 14);
    // The clock is rings of 8 and 16 seeds round the tip of the stalk: each
    // seed is one of these places, mirrored and transposed. The outer seeds
    // on one side may blow away once it is full grown.
    static const int8_t seeds[5][2] = {{3, 0}, {2, 2}, {5, 0}, {5, 2}, {4, 4}};
    const float puff = grown(r, t, 24);
    const int clock_x = nearest(x), clock_y = nearest(y);
    const bool blown = chance(r, 0.4f) && grown(r, t + 34, 1) > 0;
    if (puff > 0) {
        line(r, t, t, clock_x - 1, clock_y, clock_x + 1, clock_y, 1);
        line(r, t, t, clock_x, clock_y - 1, clock_x, clock_y + 1, 1);
    }
    for (int i = 0; i < 20 && puff > 0; i++) {
        const int dx = nearest((i & 1 ? -1 : 1) * seeds[i / 4][0] * puff);
        const int dy = nearest((i & 2 ? -1 : 1) * seeds[i / 4][1] * puff);
        if (blown && i >= 8 && dx > 0) {
            dot(r, t, clock_x + dx + 4 + i % 5, clock_y + dy - 1 - i % 3);
            continue;
        }
        dot(r, t, clock_x + dx, clock_y + dy);
        dot(r, t, clock_x + dy, clock_y + dx);
    }
}

// Plants with storage organs.

// A carrot: a stout storage root drawn in outline, thinning to a tail, with
// only short laterals, under a tuft of feathery fronds.
static void carrot(struct roots *r) {
    struct habit *h = &r->habit;
    h->wander = uniform(r, 0.02f, 0.08f);
    h->plumb = 0.7f;
    h->droop = uniform(r, 0.9f, 0.97f);
    h->branching = uniform(r, 0.15f, 0.45f);
    h->spread = uniform(r, 1.1f, 1.5f);
    h->reach = uniform(r, 4, 12);
    h->profile = uniform(r, -0.2f, 0.5f);
    h->taper = uniform(r, 0.25f, 0.7f);
    h->stout = uniform(r, 3, 6.5f);
    h->subsoil = 1;

    const int x = between(r, 28, 44);
    sow(r, x);
    root(r, x, SEED_Y(r) + 1, 0, uniform(r, 0.62f, 1) * room(r), 1, 0, 1);

    const int fronds = between(r, 3, 6);
    const float fan = uniform(r, 0.4f, 0.9f);
    for (int i = 0; i < fronds; i++) {
        float fx = x, fy = r->soil + 1;
        float ang = (i / (float)(fronds - 1) * 2 - 1) * fan + uniform(r, -0.1f, 0.1f);
        const float bend = copysignf(uniform(r, 0.005f, 0.03f), ang);
        const float bare = uniform(r, 0.3f, 0.5f);
        stalk(r, &fx, &fy, &ang, bend, between(r, 18, 29), 1, bare, 6 + i * 9);
    }
}

// A potato: the seed tuber, which is there from the start, with fine roots
// growing from under it and a leafy stem from the top of it. From the stem
// below ground a few stolons run out sideways, the later ones on each side
// turning deeper, and at the end of each a new tuber swells, with an eye or
// two. The tubers keep clear of each other, and the roots go round them.
static void potato(struct roots *r) {
    fibrous(r);

    float x = between(r, 30, 38), y = r->soil + 8, ang = 0;
    oval(r, x, y + 3, 4, 3, 0);
    lump(r, x, y + 3, 4, 3);
    const int stolons = between(r, 2, 4);
    for (int i = 0; i < stolons; i++) {
        // Stolons leave the stem on alternate sides, the first ones lowest.
        // Their angle is measured like a root's: 0 is straight down.
        const float side = i % 2 ? -1 : 1;
        float sx = x, sy = y - 2 - i, out = side * 1.45f;
        float t = 10 + i * 8;
        const int steps = i < 2 ? between(r, 4, 5) : between(r, 8, 9);
        for (int step = 0; step < steps; step++) {
            out += (side * (step < 3 ? 1.45f : 0.4f) - out) * 0.4f + uniform(r, -0.08f, 0.08f);
            const float nx = sx + 2 * sine(out), ny = sy + 2 * cosine(out);
            segment(r, t, t + 3, sx, sy, nx, ny, 1);
            t += 3;
            sx = nx;
            sy = ny;
        }
        // The tuber grows away from the end of the stolon, lower down if
        // that is what it takes to keep clear of the others.
        const int rx = between(r, 3, 4) - i / 3, ry = rx - 1;
        int tuber_x = nearest(sx), tuber_y = nearest(sy);
        while (tuber_y < r->soil + 30 && touching(r, tuber_x + side * rx, tuber_y, rx + 1)) {
            tuber_y++;
        }
        line(r, t, t, nearest(sx), nearest(sy), tuber_x, tuber_y, 1);
        lump(r, tuber_x + side * rx, tuber_y, rx, ry);
        const float fat = grown(r, t, 40);
        if (fat > 0) {
            const int now_rx = 1 + (int)((rx - 1) * fat + 0.5f);
            const int now_ry = 1 + (int)((ry - 1) * fat + 0.5f);
            tuber_x += side * now_rx;
            oval(r, tuber_x, tuber_y, now_rx, now_ry, t);
            if (now_rx > 2) {
                dot(r, t, tuber_x - 1, tuber_y);
            }
            if (now_rx > 3) {
                dot(r, t, tuber_x + 2, tuber_y - 1);
            }
        }
    }
    const float depth = uniform(r, 0.35f, 0.8f) * room(r);
    const float fan = uniform(r, 0.6f, 1.1f);
    tuft(r, x, y + 7, between(r, 4, 7), 2, fan, depth, 1);

    const int rise = 8 + between(r, 4, 6);
    float t = stalk(r, &x, &y, &ang, uniform(r, -0.01f, 0.01f), rise, 2, 1, 4);
    const float width = uniform(r, 2, 2.6f);
    for (int i = between(r, 3, 5); i > 0; i--) {
        const float side = i % 2 ? -1 : 1;
        const int size = between(r, 6, 9);
        leaf(r, x, y, ang + side * uniform(r, 0.9f, 1.3f), side * 0.02f, size, width, 0.3f, t);
        t = stalk(r, &x, &y, &ang, 0, between(r, 3, 4), 1, 1, t + 4);
    }
    leaf(r, x, y, ang, 0, between(r, 6, 8), width, 0.3f, t);
}

// A bulb, which is there from the start and swells: a closed outline widening
// from a neck at the surface down to a flat plate, with the edges of its
// scales inside it. A dense beard of straight roots hangs from the plate, few
// of them getting into the C horizon. Two or three long leaves rise from the
// neck, and maybe a stalk with a bud.
static void bulb(struct roots *r) {
    struct habit *h = &r->habit;
    h->wander = uniform(r, 0.01f, 0.04f);
    h->plumb = uniform(r, 0.85f, 0.95f);
    h->subsoil = uniform(r, 0.05f, 0.25f);

    const int x = between(r, 28, 40);
    const float girth = uniform(r, 5, 7.5f) * (0.6f + 0.4f * grown(r, 0, 70));
    const int rows = between(r, 6, 8);
    float y = r->soil + 1, half = girth * 0.3f;
    segment(r, 0, 0, x - half, y, x + half, y, 1);
    for (int i = 1; i <= rows; i++) {
        const float next = girth * sine(PI * (0.1f + 0.75f * i / rows));
        for (int side = -1; side <= 1; side += 2) {
            segment(r, 0, 0, x + side * half, y, x + side * next, y + 2, 1);
            segment(r, 0, 0, x + side * half * 0.45f, y, x + side * next * 0.45f, y + 2, 1);
        }
        half = next;
        y += 2;
    }
    segment(r, 0, 0, x - half, y, x + half, y, 2);

    // The roots leave the middle of the plate, which is there however small
    // the bulb still is.
    const float depth = uniform(r, 0.35f, 0.7f) * (BOTTOM - y);
    const float fan = uniform(r, 0.3f, 0.6f);
    tuft(r, x, y + 1, between(r, 7, 11), 1.5f, fan, depth, 1);

    const int leaves = between(r, 2, 3);
    const int length = between(r, 24, 31);
    const float width = uniform(r, 1.6f, 2.3f);
    for (int i = 0; i < leaves; i++) {
        const float out = (i - (leaves - 1) * 0.5f) * uniform(r, 0.35f, 0.55f);
        const int size = length - between(r, 0, 5);
        leaf(r, x, r->soil + 1, out, copysignf(uniform(r, 0.005f, 0.02f), out), size, width, 0.2f,
             6 + i * 8);
    }
    if (chance(r, 0.4f)) {
        float bx = x, by = r->soil + 1, up = uniform(r, -0.05f, 0.05f);
        const float t = stalk(r, &bx, &by, &up, 0, between(r, 22, 27), 1, 1, 30);
        leaf(r, bx, by, up, 0, 6, 2.2f, 0, t);
    }
}

// Grasses.

// A grass: a tuft of fine roots of much the same size fanning out from the
// crown, few of which get into the C horizon, under a tuft of blades and maybe
// a stalk in flower.
static void grass(struct roots *r) {
    fibrous(r);

    const int x = between(r, 28, 44);
    sow(r, x);
    const float depth = uniform(r, 0.47f, 1) * room(r);
    const float fan = uniform(r, 0.45f, 0.95f);
    tuft(r, x, SEED_Y(r) + 1, between(r, 5, 9), 1.5f, fan, depth, 1);

    const int blades = between(r, 4, 8);
    const float open = uniform(r, 0.3f, 0.8f);
    const int tall = between(r, 14, 24);
    for (int i = 0; i < blades; i++) {
        float bx = x, by = r->soil + 1;
        float ang = (i / (float)(blades - 1) * 2 - 1) * open + uniform(r, -0.1f, 0.1f);
        const float bend = copysignf(uniform(r, 0.005f, 0.035f), ang);
        stalk(r, &bx, &by, &ang, bend, tall + between(r, -4, 6), 1, 1, 6 + i * 5);
    }
    if (chance(r, 0.5f)) {
        float bx = x, by = r->soil + 1, ang = uniform(r, -0.1f, 0.1f);
        const int rise = between(r, 28, 33);
        stalk(r, &bx, &by, &ang, uniform(r, -0.01f, 0.01f), rise, 1, 0.7f, 40);
    }
}

// A creeping grass, wide rather than deep: a thin, gently waving rhizome
// running a few pixels under the surface from the seed towards the far side of
// the sheet. At evenly spaced nodes a small tuft of fine roots hangs down,
// fanning out by less than half the gap to the next node, and a small tiller
// of blades comes up; the younger ones are smaller. The tip of the rhizome
// turns up.
static void creeper(struct roots *r) {
    struct habit *h = &r->habit;
    h->wander = uniform(r, 0.03f, 0.08f);
    h->plumb = 0.75f;
    h->subsoil = 1;

    const float dir = either_side(r);
    const int start = between(r, 6, 9);
    float x = dir > 0 ? LEFT + start : RIGHT - start, y = SEED_Y(r) + 1;
    sow(r, x);

    const int steps = between(r, 11, 14);
    const int gap = between(r, 4, 5);
    const float bed = r->soil + uniform(r, 5, 9);
    const float fan = gap * uniform(r, 0.13f, 0.16f);
    const float depth = uniform(r, 22, 38);
    const int tall = between(r, 6, 12);
    // The rhizome's angle is measured like a root's: 0 is straight down.
    float ang = dir * 0.8f;
    for (int i = 0; i <= steps; i++) {
        const float t = 1 + i * 4;
        const float age = 1 - 0.5f * i / steps;
        if (i % gap == 0) {
            tuft(r, x, y, between(r, 3, 4), 0, fan, depth * age, t);
            // The tiller rises to the surface and parts into blades there.
            float tx = x, ty = y, up = uniform(r, -0.1f, 0.1f);
            const float parts = stalk(r, &tx, &ty, &up, 0, (int)(y - r->soil), 1, 1, t + 4);
            const int blades = between(r, 2, 3) + (i == 0);
            for (int j = 0; j < blades; j++) {
                float bx = tx, by = ty;
                float out =
                    up + (j / (float)(blades - 1) - 0.5f) * 0.8f + uniform(r, -0.15f, 0.15f);
                const int rise = (int)(tall * age) + between(r, -1, 2);
                stalk(r, &bx, &by, &out, copysignf(uniform(r, 0.005f, 0.03f), out), rise, 1, 1,
                      parts);
            }
        }
        if (i == steps) {
            break;
        }
        // It turns back towards the depth it keeps to, which makes it wave.
        ang += (dir * (1.55f + (y - bed) * 0.06f) - ang) * 0.5f + uniform(r, -0.2f, 0.2f);
        const float nx = x + 3 * sine(ang);
        const float down = y + 3 * cosine(ang);
        const float ny = down > r->soil + 3 ? down : r->soil + 3;
        segment(r, t, t + 4, x, y, nx, ny, 1);
        x = nx;
        y = ny;
    }
    // The tip is a stalk, whose angle is measured from straight up.
    float up = dir * 1.4f;
    stalk(r, &x, &y, &up, -dir * 0.2f, 4, 1, 1, 1 + steps * 4);
}

// Maize: a tall stalk in joints, with a long leaf arching out and over from
// each of the upper ones and a tassel on top. Thick prop roots arch out of the
// two lowest joints and down into the soil, over a tuft of fine roots, some of
// which go on into the C horizon. The soil is low on the sheet to leave room.
static void maize(struct roots *r) {
    fibrous(r);

    float x = between(r, 30, 38), y = r->soil + 1, ang = uniform(r, -0.03f, 0.03f);
    sow(r, x);
    const float depth = uniform(r, 0.55f, 0.95f) * room(r);
    const float fan = uniform(r, 0.4f, 0.8f);
    tuft(r, x, SEED_Y(r) + 1, between(r, 5, 8), 1.5f, fan, depth, 1);

    const int joints = between(r, 6, 7);
    float t = 6;
    for (int i = 0; i < joints; i++) {
        t = joint(r, &x, &y, ang, i < 2 ? 5 : between(r, 6, 7), i < 3 ? 3 : 2, t);
        ang += uniform(r, -0.04f, 0.04f);
        const float side = i % 2 ? -1 : 1;
        if (i < 2) {
            for (int both = -1; both <= 1; both += 2) {
                const float reach = uniform(r, 18, 28) + 6 * i;
                root(r, x + both, y, both * uniform(r, 0.9f, 1.2f), reach, 2, 0, t);
            }
        } else {
            float lx = x, ly = y, out = ang + side * uniform(r, 0.4f, 0.7f);
            const int reach = between(r, 14, 22);
            stalk(r, &lx, &ly, &out, side * uniform(r, 0.05f, 0.08f), reach, 1, 1, t);
        }
    }
    stalk(r, &x, &y, &ang, 0, 6, 1, 0.1f, t);
}

// Low and odd plants.

// A rosette: a short taproot whose laterals spread out wide and shallow, with
// rootlets hanging from them, under a few long, narrow leaves spreading low
// over the soil to both sides, their tips slightly raised, and maybe some
// shorter leaves standing a little higher between them.
static void rosette(struct roots *r) {
    struct habit *h = &r->habit;
    h->wander = uniform(r, 0.03f, 0.1f);
    h->plumb = 0.8f;
    h->droop = uniform(r, 0.975f, 0.995f);
    h->branching = uniform(r, 0.55f, 0.9f);
    h->fine = uniform(r, 0.2f, 0.45f);
    h->spread = uniform(r, 1.2f, 1.5f);
    h->reach = uniform(r, 22, 32);
    h->profile = uniform(r, 0, 0.5f);
    h->taper = uniform(r, 0.5f, 1);
    h->subsoil = 1;

    float x = between(r, 32, 40), y = r->soil + 1, ang = 0;
    sow(r, x);
    root(r, x, SEED_Y(r) + 1, 0, uniform(r, 30, 55), 3, 0, 1);

    const float t = stalk(r, &x, &y, &ang, 0, 4, 2, 1, 6);
    const int leaves = between(r, 3, 5);
    const int length = between(r, 20, 27);
    const float width = uniform(r, 1.6f, 2.4f);
    const float tip = uniform(r, 0.3f, 1);
    const float lift = uniform(r, 0.008f, 0.02f);
    // On alternate sides, from the lowest and longest leaves, which lie
    // flat, to the shortest, so the youngest leaves come last.
    for (int i = 0; i < leaves; i++) {
        const int side = i % 2 ? -1 : 1, rank = i / 2;
        const float out = 1.55f - 0.35f * rank + uniform(r, -0.08f, 0.08f);
        leaf(r, x, y, side * out, -side * lift, (int)((length - 7 * rank) * uniform(r, 0.75f, 1)),
             width, tip, t + i * 6);
    }
}

// A frond of a fern, whose foot comes straight up from (x, y) to the surface.
// From there it goes at angle ang (0 is straight up), arching by bend at each
// pixel. It comes up coiled from time t0 and unrolls from the surface,
// lengthening as it does, until `most` of it is open: 1 for all of it.
// If not all of it opens, it keeps a coil: a fiddlehead.
// The open part has side branches in pairs, longer as they age, up to
// r->pinna near its foot and shorter towards its tip; the rest is a spiral at
// its end, which winds tighter towards its middle.
static void frond(struct roots *r, float x, float y, float ang, float bend, int length, float most,
                  float t0) {
    const float span = length * 3;
    const float age = !due(r, t0) ? 0 : due(r, t0 + span) ? 1 : (r->now - t0) / span;
    // The coil is a part of what has yet to open, less while it is coming up.
    const int open = length * most * age;
    const int whole = open + (length - open) * 0.55f * (age * 8 < 1 ? age * 8 : 1);
    float ux = sine(ang), uy = -cosine(ang);
    grown(r, t0 + span, 14);
    segment(r, t0, t0, x, y, x, r->soil - 1, 1);
    y = r->soil - 1;
    for (int i = 0; i < length; i++) {
        float by = bend + uniform(r, -0.03f, 0.03f);
        if (i >= whole || !due(r, t0)) {
            continue;
        }
        if (i >= open) {
            // The spiral: a pixel's turn is as sharp as its circle is small.
            const float radius = 0.7f + (1 + (whole - open) * 0.16f) * (whole - i) / (whole - open);
            by = copysignf(radius > 1.1f ? 1 / radius : 0.9f, bend);
        }
        turn(&ux, &uy, by);
        segment(r, t0, t0, x, y, x + ux, y + uy, 1);
        x += ux;
        y += uy;
        if (i < open && i % 3 == 0 && i * 5 > length) {
            // The branches leave at 1.1 radians to either side.
            const float opened = t0 + span * (i + 1) / (length * most);
            const float branch = r->pinna * (1.1f - i / (float)length) * grown(r, opened, 14);
            for (int side = -1; side <= 1 && branch >= 1; side += 2) {
                segment(r, t0, t0, x, y, x + branch * (0.454f * ux - side * 0.891f * uy),
                        y + branch * (0.454f * uy + side * 0.891f * ux), 1);
            }
        }
    }
}

// A fern: a knobbly rhizome just under the surface, with wiry roots that
// hardly branch, and three to five fronds, which come up one after another as
// coils and unroll. The last of them, at the growing end of the rhizome, stays
// partly coiled, as a fiddlehead.
static void fern(struct roots *r) {
    fibrous(r);
    r->habit.wander = uniform(r, 0.05f, 0.12f);
    r->habit.branching = uniform(r, 0.02f, 0.1f);
    r->pinna = uniform(r, 4, 6);

    const float dir = either_side(r);
    const int length = between(r, 10, 16), y = SEED_Y(r) + 1;
    const int x = between(r, 30, 38) - dir * length / 2;
    const int thick = 1 + (int)(2 * grown(r, 1, THICKEN) + 0.5f);
    sow(r, x);
    line(r, 1, 1 + length * 0.5f, x, y, x + dir * length, y, thick);
    for (int knob = 2; knob < length && thick == 3; knob += 3) {
        dot(r, 1 + knob * 0.5f, x + dir * knob, y + (knob % 2 ? 2 : -2));
    }
    const float depth = uniform(r, 0.3f, 0.7f) * room(r);
    const float fan = uniform(r, 0.3f, 0.7f);
    tuft(r, x + dir * length / 2, y, between(r, 4, 7), length / 2, fan, depth, 2 + length * 0.5f);

    const int fronds = between(r, 3, 5);
    for (int i = 0; i < fronds - 1; i++) {
        // The open fronds lean back from the way the rhizome grows, the
        // older ones further.
        const float out = (i * 0.8f / (fronds - 2) - 0.7f) * dir + uniform(r, -0.1f, 0.1f);
        const int size = between(r, 24, 34);
        frond(r, x + dir * length * (i + 0.5f) / fronds, y - 1, out,
              copysignf(uniform(r, 0.01f, 0.025f), out), size, 1, 10 + i * 14);
    }
    // The youngest, at the growing end, is still a fiddlehead.
    const float most = uniform(r, 0.3f, 0.45f);
    const int size = between(r, 26, 34);
    frond(r, x + dir * (length - 1), y - 1, dir * uniform(r, 0.5f, 0.8f), dir * 0.01f, size, most,
          10 + fronds * 14);
}

// A cactus: above ground, a fat column in outline with a domed top, ribs and
// spines, which is what sets it apart. It starts as a small dome and rises,
// filling out as it goes. Its foot is buried: the outline goes on a little
// way below the surface and closes there, round the seed. From the bottom of
// the foot a short anchor root goes down, and from its sides a few long roots
// with rootlets spread wide, wavering, just under the surface.
static void cactus(struct roots *r) {
    struct habit *h = &r->habit;
    h->wander = uniform(r, 0.06f, 0.12f);
    h->plumb = 0.8f;
    h->droop = 0.995f;
    h->branching = uniform(r, 0.2f, 0.5f);
    h->fine = uniform(r, 0.25f, 0.45f);
    h->spread = uniform(r, 1.1f, 1.4f);
    h->reach = uniform(r, 5, 9);
    h->taper = 0.6f;
    h->subsoil = 1;

    const int x = between(r, 30, 38);
    const float full_girth = uniform(r, 5, 9);
    const int foot = full_girth < 7 ? 3 : 4, deep = r->soil + 5;
    sow(r, x);
    const float anchor = uniform(r, 10, 22);
    root(r, x, deep, uniform(r, -0.1f, 0.1f), anchor, 2, 0, 6);
    for (int i = between(r, 2, 4); i > 0; i--) {
        const float side = i % 2 ? -1 : 1;
        const float reach = uniform(r, 22, 34);
        root(r, x + side * foot, r->soil + 1 + i, side * uniform(r, 1.25f, 1.4f), reach, 1, 1,
             6 + i * 5);
    }

    const int full_rows = (int)uniform(r, 14, 31 - 1.8f * full_girth);
    const float rise = grown(r, 6, full_rows * 5);
    const float girth = full_girth * (0.4f + 0.6f * rise);
    const int rows = 1 + (int)((full_rows - 1) * rise + 0.5f);
    float y = r->soil, half = girth * 0.85f > foot ? girth * 0.85f : foot;
    line(r, 6, 6, x - foot, deep, x + foot, deep, 1);
    for (int i = 1; i <= rows; i++) {
        // The top is a dome as high as the column is wide either side.
        const float top = (rows - i) * 2 / girth;
        const float next = top < 1 ? girth * sine(PI / 2 * top * (2 - top)) : girth;
        for (int side = -1; side <= 1; side += 2) {
            if (i == 1) {
                // The foot's side, and out along the surface to the column's.
                line(r, 6, 6, x + side * foot, deep, x + side * foot, r->soil, 1);
                segment(r, 6, 6, x + side * foot, y, x + side * half, y, 1);
            }
            segment(r, 6, 6, x + side * half, y, x + side * next, y - 2, 1);
            segment(r, 6, 6, x + side * half * 0.4f, y, x + side * next * 0.4f, y - 2, 1);
            if (i % 2 == 0 && next >= 2) {
                segment(r, 6, 6, x + side * next, y - 2, x + side * (next + 2), y - 3, 1);
            }
        }
        half = next;
        y -= 2;
    }
}

// Water plants.

// Water `deep` over the soil line, which is there from the start: ripples on
// its surface, which is as wide as the soil line, and a few dashes in it.
// Returns the y of the surface.
static int water(struct roots *r, int deep) {
    const int surface = r->soil - deep;
    for (int x = AXIS_X; x < W; x += 6) {
        line(r, 0, 0, x, surface - 1, x + 1, surface - 1, 1);
        line(r, 0, 0, x + 2, surface, x + 5, surface, 1);
    }
    for (int i = between(r, 3, 5); i > 0; i--) {
        const int x = between(r, LEFT, RIGHT - 4), y = between(r, surface + 6, r->soil - 8);
        line(r, 0, 0, x, y, x + 3, y, 1);
    }
    return surface;
}

// A water lily, for which the sheet is a pond: the soil line is the mud, with
// water above it. In the mud, a rhizome that thickens, with fine roots under
// it. From the rhizome long stalks rise
// through the water, and when one reaches the surface a pad with a slit in it
// spreads out there, or on the last one maybe a flower opens.
static void water_lily(struct roots *r) {
    fibrous(r);

    const int surface = water(r, between(r, 34, 42));

    const float dir = either_side(r);
    const int start = between(r, 14, 22), length = between(r, 12, 20);
    const int x = dir > 0 ? start : W - start, y = SEED_Y(r) + 1;
    sow(r, x);
    line(r, 1, 1 + length * 0.5f, x, y, x + dir * length, y,
         1 + (int)(2 * grown(r, 1, THICKEN) + 0.5f));
    const float depth = uniform(r, 0.35f, 0.8f) * room(r);
    const float fan = uniform(r, 0.2f, 0.5f);
    tuft(r, x + dir * length / 2, y, between(r, 6, 9), length / 2, fan, depth, 2 + length * 0.5f);

    const int stalks = between(r, 2, 4);
    const int first = between(r, 11, 14), apart = between(r, 13, 15);
    const bool flower = chance(r, 0.6f);
    for (int i = 0; i < stalks; i++) {
        // Each stalk sways on its way up from the rhizome to its place.
        const float from = x + dir * length * (i + 1) / stalks;
        const int to = first + (dir > 0 ? i : stalks - 1 - i) * apart;
        const float sway = uniform(r, -3, 3);
        const int steps = (y - surface) / 3;
        float sx = from, sy = y - 1, t = 8 + i * 10;
        for (int j = 1; j <= steps; j++) {
            const float u = j / (float)steps;
            // It bows one way below the middle of its rise, the other above.
            const float bow = sway * 10.4f * u * (1 - u) * (1 - 2 * u);
            const float nx = from + (to - from) * u * u * (3 - 2 * u) + bow;
            const float ny = y - 1 + (surface - y + 1) * u;
            segment(r, t, t + 4.5f, sx, sy, nx, ny, 1);
            t += 4.5f;
            sx = nx;
            sy = ny;
        }
        if (flower && i == stalks - 1) {
            for (int petal = -1; petal <= 1; petal++) {
                leaf(r, to, surface - 1, petal * 0.8f, 0, petal ? 7 : 8, 1.8f, 0, t);
            }
            continue;
        }
        // The pad lies on the water, however big it has got.
        const float spread = grown(r, t, 30);
        if (spread > 0) {
            const int rx = 1 + (int)(between(r, 3, 4) * spread + 0.5f), ry = rx > 2 ? 2 : 1;
            oval(r, to, surface - ry, rx, ry, t);
            line(r, t, t, to, surface - ry, to, surface - 1, 1);
        }
    }
}

// A mangrove, standing in water over mud: a thin stem from the mud carries a
// short, thick trunk above the water, with a small crown of leaves on a few
// twigs. Stilt roots arch out from the foot of the trunk, the higher ones
// further, and down through the water into the mud, where they branch.
static void mangrove(struct roots *r) {
    fibrous(r);
    r->habit.plumb = uniform(r, 0.88f, 0.93f);
    r->habit.taper = 0.5f;

    const int deep = between(r, 18, 26);
    water(r, deep);
    float x = between(r, 28, 40), y = r->soil + 1, ang = 0;
    sow(r, x);
    const float taproot = uniform(r, 0.3f, 0.6f) * room(r);
    root(r, x, SEED_Y(r) + 1, uniform(r, -0.1f, 0.1f), taproot, 2, 0, 1);
    float t = stalk(r, &x, &y, &ang, 0, deep + between(r, 3, 6), 1, 1, 4);

    const float lean = uniform(r, -0.1f, 0.1f);
    for (int i = between(r, 4, 7) - 1; i >= 0; i--) {
        // On alternate sides, in pairs each 3 pixels higher up the trunk and
        // leaving it at a wider angle, so that they do not cross.
        const float side = i % 2 ? -1 : 1, up = 3 * (i / 2);
        const float reach = (r->soil - y + up) * 1.3f + uniform(r, 8, 25);
        root(r, x + up * sine(lean), y - up * cosine(lean),
             side * (0.75f + 0.07f * up + uniform(r, -0.08f, 0.08f)), reach, 2, 0, t + 4 + i * 6);
    }
    t = joint(r, &x, &y, lean, between(r, 9, 11), 3, t);
    const int top = between(r, 3, 6);
    t = joint(r, &x, &y, lean + uniform(r, -0.1f, 0.1f), top, 3, t);
    for (int twig = -1; twig <= 1; twig++) {
        float tx = x, ty = y, out = ang + twig * uniform(r, 0.6f, 0.9f);
        const float tip = stalk(r, &tx, &ty, &out, 0, between(r, 4, 6), 1, 1, t);
        for (int side = -1; side <= 1; side += 2) {
            const int size = between(r, 6, 8);
            leaf(r, tx, ty, out + side * uniform(r, 0.4f, 0.8f), 0, size, 2.2f, 0.2f, tip);
        }
    }
}

// A fungus.

// The cap of a mushroom, sitting on (x, y): a dome rx to either side and ry
// high in outline, closed along its underside, with gills hinted below that.
static void cap(struct roots *r, int x, int y, int rx, int ry, float t) {
    for (int dy = 0; dy <= ry; dy++) {
        // As for the upper half of an oval.
        const int half = span(dy, rx, ry), next = dy < ry ? span(dy + 1, rx, ry) + 1 : 0;
        const int from = next < half ? next : half;
        line(r, t, t, x + from, y - dy, x + half, y - dy, 1);
        line(r, t, t, x - from, y - dy, x - half, y - dy, 1);
    }
    line(r, t, t, x - rx, y, x + rx, y, 1);
    for (int gill = 2; gill < rx; gill += 2) {
        dot(r, t, x - gill, y + 1);
        dot(r, t, x + gill, y + 1);
    }
}

// The most mushrooms that a fungus has, and the columns of its web.
#define MAX_MUSHROOMS 3
#define WEB_COLUMNS 9

// The web of a fungus under mushrooms standing at the xs in `at`, from left
// to right: threads from knot to knot of a net, six pixels by five, whose
// knots are each moved a little. It starts at the foot of the first mushroom
// and runs along under the others. Elsewhere a thread is likelier near a
// mushroom and in the upper horizons, and it only grows from a knot that the
// web has reached, at the time it got there, so that the web is always in one
// piece.
static void web(struct roots *r, const int at[], int mushrooms) {
    struct knot {
        uint8_t x, y;
        uint8_t reached; // the time the web got here, or 0 if it has not
    } above[WEB_COLUMNS] = {0}, row[WEB_COLUMNS];
    for (int j = 0; r->soil + 4 + j * 5 < BOTTOM - 4; j++) {
        for (int i = 0; i < WEB_COLUMNS; i++) {
            struct knot *knot = &row[i];
            knot->x = LEFT + 2 + i * 6 + (j % 2) * 3 + between(r, -2, 2);
            knot->y = r->soil + 4 + j * 5 + between(r, 0, 2);
            knot->reached = j == 0 && abs(knot->x - at[0]) <= 5 ? 2 : 0;
            // How near the nearest mushroom's foot is decides how likely a
            // thread is.
            float near = W;
            for (int m = 0; m < mushrooms; m++) {
                const float far = fabsf(knot->x - (float)at[m]) + (knot->y - r->soil);
                near = far < near ? far : near;
            }
            float likely = near < 14 ? 0.9f : near > 44 ? 0.15f : 0.9f - (near - 14) * 0.025f;
            likely *= 1 - 0.45f * zone_at(r, knot->y);
            // The knots that this one may be joined to: the two above it, and
            // the one before it in its row, which it always is along the top
            // from the first mushroom to the last.
            for (int which = 0; which < 3; which++) {
                const int k = which == 2 ? i - 1 : i + which - 1 + j % 2;
                const bool runner = j == 0 && knot->x > at[0] && knot->x < at[mushrooms - 1] + 6;
                if (k < 0 || k >= WEB_COLUMNS || (j == 0 && which < 2) ||
                    !(chance(r, likely) || runner)) {
                    continue;
                }
                const struct knot *other = which == 2 ? &row[k] : &above[k];
                if (!other->reached && (which < 2 || !knot->reached)) {
                    continue;
                }
                // The thread grows a pixel per unit of time from whichever
                // end the web got to first.
                const int dx = abs(knot->x - other->x), dy = abs(knot->y - other->y);
                const int length = dx > dy ? dx : dy;
                if (other->reached && (!knot->reached || other->reached < knot->reached)) {
                    line(r, other->reached, other->reached + length, other->x, other->y, knot->x,
                         knot->y, 1);
                    if (!knot->reached) {
                        knot->reached =
                            other->reached + length < 250 ? other->reached + length : 250;
                    }
                } else {
                    line(r, knot->reached, knot->reached + length, knot->x, knot->y, other->x,
                         other->y, 1);
                }
            }
            // A mushroom's foot is joined to the knots just under it.
            for (int m = 0; m < mushrooms && j == 0; m++) {
                if (knot->reached && abs(knot->x - at[m]) <= 5) {
                    line(r, knot->reached, knot->reached, at[m], r->soil + 1, knot->x, knot->y, 1);
                }
            }
        }
        for (int i = 0; i < WEB_COLUMNS; i++) {
            above[i] = row[i];
        }
    }
}

// Mushrooms: the web of a fungus through the topsoil, which spreads first,
// and on it one to three mushrooms, each of which starts as a pin and grows a
// stalk and a domed cap.
static void mushroom(struct roots *r) {
    int at[MAX_MUSHROOMS];
    const int mushrooms = between(r, 1, MAX_MUSHROOMS);
    at[0] = between(r, 14, 14 + (MAX_MUSHROOMS - mushrooms) * 18);
    for (int m = 1; m < mushrooms; m++) {
        at[m] = at[m - 1] + between(r, 18, 21);
    }
    web(r, at, mushrooms);
    for (int m = 0; m < mushrooms; m++) {
        float x = at[m], y = r->soil;
        const float t = 30 + abs(at[m] - at[0]) + m * 8;
        const int rx = between(r, 4, 7), ry = between(r, 3, 5);
        const int stem = between(r, 5, 12);
        joint(r, &x, &y, uniform(r, -0.12f, 0.12f), stem, 2, t);
        const float swell = grown(r, t, 50);
        if (swell > 0) {
            cap(r, nearest(r->tip_x), nearest(r->tip_y), 1 + (int)((rx - 1) * swell + 0.5f),
                1 + (int)((ry - 1) * swell + 0.5f), t);
        }
    }
}

// The kinds of plant, in the same groups as above.
static void (*const kinds[])(struct roots *r) = {
    bean,    oak,   sunflower, dandelion, carrot, potato,     bulb,     grass,
    creeper, maize, rosette,   fern,      cactus, water_lily, mangrove, mushroom,
};

// The soil surface while the shoot is being measured, and the highest and
// lowest that it can be on the sheet.
#define TRIAL_SOIL 100
#define MIN_SOIL 22
#define MAX_SOIL 68

// Sets up the whole of the plant with this seed, and plots it as it is at
// time t.
static void plant(struct roots *r, uint32_t seed, float t, roots_plot_fn plot_fn, void *arg) {
    r->rng = mix(seed);
    void (*const grow)(struct roots *r) =
        kinds[between(r, 0, sizeof(kinds) / sizeof(kinds[0]) - 1)];

    // The soil: its A horizon can be thin or deep, and on one sheet in three
    // there is a B horizon under it. How much of the room there is for them
    // they take up is settled before the plant, like the gap to leave above
    // it, so that the plant is the same when it is measured as when drawn.
    const bool three = between(r, 0, 2) == 0;
    const float topsoil = uniform(r, 0, 1), subsoil = uniform(r, 0, 1);
    const int gap = between(r, 3, 8), low = MIN_SOIL + between(r, 0, 8);
    const uint32_t rng = r->rng;

    // The soil surface goes just far enough down the sheet for the shoot,
    // full grown, to fit above it, which a trial run without roots finds
    // out. Under a low plant it goes a little further down than that, by an
    // amount that differs from sheet to sheet, and it always stays high
    // enough to leave the roots room.
    int soil = TRIAL_SOIL;
    for (int trial = 1; trial >= 0; trial--) {
        *r = (struct roots){
            .rng = rng,
            .under = mix(~seed),
            .measuring = trial,
            .top = TRIAL_SOIL,
            .soil = soil,
            .now = trial ? 1e9f : t,
            .plot = plot_fn,
            .arg = arg,
            .pinna = 5,
        };
        if (!trial) {
            // Each horizon is at least 20 pixels deep, and the C horizon at
            // least 30, so that all of them show.
            const int room = H - 30 - soil - (three ? 40 : 20);
            r->below_a = soil + 20 + (int)(topsoil * (room + 0.99f));
            r->below_b = r->below_a;
            if (three) {
                r->below_b += 20 + (int)(subsoil * (soil + room + 20.99f - r->below_a));
            }
            sheet(r);
        }
        grow(r);
        soil = TRIAL_SOIL - r->top + gap;
        soil = soil < low ? low : soil > MAX_SOIL ? MAX_SOIL : soil;
    }
}

float roots_draw(uint32_t seed, float t, roots_plot_fn plot, void *arg) {
    struct roots r;
    plant(&r, seed, t, plot, arg);
    return r.last;
}
