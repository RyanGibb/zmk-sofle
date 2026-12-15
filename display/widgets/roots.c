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

// Plants are laid out inside this part of the sheet.
#define LEFT (AXIS_X + 3)
#define RIGHT (W - 4)
#define BOTTOM (H - 4)

// The sheet is a window on to soil that goes on past it. A root runs on to
// the right-hand edge or the bottom edge, or on the left to the pixel next
// to the depth axis, as if it passed behind that, and is cut off there.
#define EDGE_LEFT (AXIS_X + 1)
#define EDGE_RIGHT (W - 1)
#define EDGE_BOTTOM (H - 1)

// The most tubers that a plant can have underground.
#define MAX_LUMPS 8

// How long a stem takes to thicken, and a storage root to swell.
#define THICKEN 40
#define SWELL 60

// How long the parts of a plant's life after its first growth take: the fall
// of its leaves, a winter, a tree's coming into leaf, the fall of a dead
// tree's branches and then of its trunk, a dead plant's collapse and the
// rotting of its roots, and the change to the sheet of the plant that grows
// from its seed. A shoot that dies back each winter regrows REGROW times as
// fast as it first grew, a mushroom comes up again FLUSH times as fast, and a
// shoot dies back RETREAT times as fast; what a plant puts up only in its
// last year grows BOLT times as fast as the rest first did.
#define AUTUMN 32
#define WINTER 6
#define SPRING 10
#define DROP 22
#define FALL 24
#define DEATH 24
#define FALLOW 8
#define REGROW 4.0f

// A tree's roots grow on as it does. Those that do so go by a clock of their
// own: their times are counted from LATE, and it is that long after LATE
// when the tree is so many hundredths of the way from a sapling to full
// grown.
#define LATE 10000.0f
#define GROWS_ON 100
#define FLUSH 2.0f
#define RETREAT 6.0f
#define BOLT 1.5f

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
    float kink;      // chance at each step that the line jogs to one side
    float plumb;     // pull of main roots back to straight down; 1 is none
    float stiff;     // how much of the lower horizons' pull a root ignores
    float droop;     // the same for laterals
    float branching; // chance of a lateral at each step of a main root
    float again;     // chance of a branch at each pixel of a lateral
    float twig;      // chance of a twig at each pixel of a root
    float late;      // how far on towards full growth a twig waits to come out
    float spread;    // angle from a main root at which laterals leave it
    float reach;     // length of the longest laterals, in pixels
    float profile;   // how much shorter laterals get down the main root
    float taper;     // fraction of a root's length over which it thins
    float stout;     // half-width of a storage root, drawn in outline, or 0
    float subsoil;   // chance that a main root gets into the C horizon
    float nodule;    // chance of a nodule at a pixel of an upper lateral
};

// Where a plant is in its life: what its seasons and its dying have done to
// it by the time of the picture. While it first grows, nothing has: both of
// its clocks are the time since it was sown, and the rest is 0.
struct stage {
    float now;    // the shoot's clock: where it is in the course of its growth
    float age;    // the time since it was sown, which what is underground goes by
    int year;     // which of its growing seasons this is, from 0
    bool last;    // whether that is the last of several
    float spring; // how far the season's regrowth has got, from 0 to 1
    float wane;   // how far its decline has got, from its prime to the winter
    float autumn; // how far the fall of the leaves has got
    float droop;  // how far the stems have sagged
    float tree;   // how far a tree has grown on from a sapling, or a plant
                  // that spreads from what it was in its first year
    float drop;   // how far the fall of a dead tree's branches has got
    float topple; // how far its trunk has fallen
    float slump;  // how far a dead shoot has sunk to the ground
    float fade;   // how much of it has crumbled away
    float rot;    // how far what is underground has rotted, from 0 to 1.5
    float flight; // how far the seed has fallen, or 0 if it has not been shed
    float sink;   // how far it has sunk from where it landed to where it grows
    float stray;  // how far from where the next plant is sown it lands, if
                  // it is not the seed of that plant
    float lost;   // and how far such a seed has rotted away
    float summer; // how far the plant's stand at full growth has got
    float wind;   // how long the wind has blown since that stand began
    float blend;  // how far the sheet has changed to the next plant's, which
                  // is drawn with this negated
    float calm;   // the time until which all of this stays as it is but the
                  // age, the summer and the wind: no later than now, if it
                  // is changing
    float rest;   // how long the plant's stand at full growth has to go
};

// A part of the sheet, from (x0, y0) to (x1, y1), both included.
struct box {
    uint8_t x0, y0, x1, y1;
};

// A box with nothing in it.
#define NOWHERE ((struct box){1, 0, 0, 0})

// A place on a main root for another main root to fork from.
struct fork {
    uint8_t x, y;      // the pixel of the root that it leaves
    uint8_t beside[4]; // the root's pixels before that one and after it
    bool made;         // whether the root got that far
    float t;           // when it did
};

// The most places that a plant's roots note for others to fork from.
#define MAX_FORKS 12
#define ASKED 6 // how many forks one root can be asked for

// A tuber, which roots go round and other tubers keep clear of.
struct lump {
    uint8_t x, y;       // its middle
    uint8_t wide, high; // how far it reaches to either side, and up and down
};

struct roots {
    uint32_t rng;   // for the plant above ground and the choices about it
    uint32_t under; // for the roots as they grow
    bool measuring; // whether this is only to find how tall the shoot is
    int pass;       // which pass over the roots this is: 0, 1 and then 2
    int mains;      // how many main roots there have been in this pass
    int laterals;   // and how many laterals
    float full;     // the time at which the shoot is full grown
    float over;     // and the time at which what it grows in its last year is
    float pace;     // the time that the roots growing now take over a pixel
    // Where a main root is asked to note a place for another to fork from it:
    // after so many of its pixels, in such a slot. No more than two.
    uint8_t fork_at[ASKED], fork_slot[ASKED];
    struct fork fork[MAX_FORKS];
    int top;     // the least y of anything, when measuring
    int soil;    // y of the soil surface
    int water;   // y of the surface of the water over it, or 0
    int mud;     // how deep the soil is under a pond that fills the sheet, or 0
    int below_a; // y where the A horizon ends
    int below_b; // y where the C horizon begins: the same if there is no B
    int lumps;
    struct lump lump[MAX_LUMPS];
    struct box den;     // what the next roots asked for start in
    struct box start;   // what the root about to grow starts in or on
    bool solid;         // whether that is reserved, or what it branches from
    uint8_t beside[4];  // the pixels of its main root next to where it leaves
    float pinna;        // length of the longest side branches of a frond
    int first;          // which lateral the next that is put out will be
    bool aside;         // whether the root about to grow leaves a storage root
    bool front;         // whether what is drawn is only noted as in front
    bool behind;        // whether what is drawn is hidden by what is in front
    float few, past;    // which of a tuft's roots go past the rest, and how far
    float splay;        // how much less a tuft's outermost roots turn down
    int teeth;          // leaves' edges are cut in every so many pixels, or 0
    float notch;        // how much of a leaf's width is left at a cut
    float tip_x, tip_y; // where the top of a jointed stem has got to
    float now;          // the time of the picture, by the shoot's clock
    float age;          // the time of the picture, since the plant was sown
    float last;         // the time at which the last part is full grown
    struct stage stage; // where the plant is in its life
    bool kept;          // whether what is drawn goes by the plant's age
    bool beyond;        // whether it grows only in the plant's last year
    bool rooting;       // whether it is a root
    bool plain;         // whether it is the sheet, which nothing wears away
    bool aloft;         // whether it is something that stays above the ground
    float fading;       // how much of it has crumbled away, if more than all
    int shedding;       // how many leaves and branches have been drawn
    float lean;         // the side that an upright stem sags to: the wider
    int top_x;          // the x of the top of the shoot, when measuring
    int sown_x, sown_y; // where the plant was sown
    int head_x, head_y; // where its seed falls from, if not from its top
    int way;            // which way round what it is sown as lies, if either
    int girth;          // how many pixels of each main root are two wide
    bool sinkers;       // whether laterals thicken likewise
    uint32_t vary;      // what makes this year's shoot differ from the first
    float less;         // how much of their length leaves and thin stems are
    float bloom;        // how much a stem's side branches are in flower
    int heads;          // how many heads of seeds with down have been drawn
    float born;         // when the piece of root being plotted grew
    bool astir;         // whether something drawn moves as the summer goes on
    float until;        // the time until which nothing drawn moves in the wind
    float tall;         // how tall the shoot is, full grown
    float joint_x;      // where the last joint of a stem that was drawn ended
    float joint_y;
    float stem;    // how long the stem that it is part of was before it
    float side;    // the side that the stem falls to when it breaks
    float piece;   // and the length of the pieces that it breaks into
    int pond, bed; // how deep its water and its mud are, once settled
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

// A plot function that plots nothing.
static void nothing(void *arg, int x, int y) {
    (void)arg;
    (void)x;
    (void)y;
}

// Laying a plant's roots is most of the work of drawing it, and they lie
// the same from one picture to the next. So as they are laid they are noted
// down, and the next picture of the same plant is drawn in one pass, with
// its roots drawn from the notes.
//
// The notes are marks, of 16 bits each: bit 15, then 7 bits, then 8. Most
// are pixels: x, which is less than W, and y. A pixel has a time at which it
// grew, which is that of the pixel before plus the pace of its root, unless
// bit 15 is set: then it is the next of the times that are kept beside the
// marks. The rest have one of the values below in place of an x. Each root
// that is launched has its marks together, those of each pass apart. They
// start with which of the times is its first; then, in the first pass, with
// two marks for where its tip got to, and in the others with its pace,
// which is that first time.
//
// With each root of the first pass is kept a number made from all that
// settles how it lies. A root is drawn from its notes only if that comes
// out the same again, and what the later passes noted only if it does for
// all of them: if not, the roots are laid afresh, and noted again. One with
// a line in it, which a storage root has for its outline, and which changes
// as it swells, is not noted in the first pass, and is laid there each
// time, like the first pass of a plant that is not noted.
//
// A build that would sooner have the memory can make KEPT_MARKS and
// KEPT_TIMES 1: then nothing is noted, and roots are laid for every picture.
enum { GROWN, NOTED, REPEATED };
enum {
    NEXT = W, // how the next pixel is unlike others, as below
    BORN,     // the time that pixels are taken to have grown at is the next
    LAST,     // the root is not full grown until the next time
    BOX,      // a box is reserved: x0 here, then x1 and y0, then y1
    FORK,     // a place to fork from is noted in this slot: x and y, then
              // the four pixels beside it, and the next time
};
// It is not taken, as most are; it is not shown; it shows from a time of
// its own, the next; or from the time that the last was taken to grow at.
enum { UNTAKEN = 1, UNSHOWN = 2, DUE = 4, SAME = 8 };
#define OWN 128
// With the number made from what is in front of a root: that there is a line
// in the root.
#define LIVE 4
// How many roots can be launched in a pass and noted, and how many marks and
// times there is room for: a plant with more is not noted. Of 30,000
// plants, the most were 30, 1937 and 501.
#define KEPT_ROOTS 48
#ifndef KEPT_MARKS
#define KEPT_MARKS 2048
#define KEPT_TIMES 512
#endif
static struct {
    uint8_t how;      // what the pass does with roots: lays them as ever,
                      // lays them and notes them, or draws them from notes
    bool kept;        // whether there are whole notes of the plant kept
    bool growing;     // whether they were made while its shoot grew
    bool again;       // whether it is the plant that was drawn last: one
                      // that is not is not noted
    bool never;       // whether to note nothing more of this plant
    bool spoilt;      // whether something could not be noted
    bool inside;      // whether a root is being laid, or drawn from notes
    bool live;        // whether there is a line in the root being laid
    bool broken;      // whether a root is not as it was when it was noted
    uint8_t breaks;   // for how many pictures running one has not been
    uint8_t roots[3]; // how many roots each pass noted
    uint8_t nth;      // how many have been launched in this pass
    uint8_t expect;   // how many there are notes of to draw
    uint8_t shy;      // the highest row that the root being noted is in,
    uint8_t shallow;  // and that any root noted is
    uint16_t marks, times;
    // Numbers made from what else settles how a root lies, as far as the
    // pass has got: what has been reserved, in order; and what is in front
    // in the surface, within two pixels above it, and higher, in any order.
    uint32_t chain, surface, near, over;
    uint32_t ends[4]; // fronted() at the end of the first pass, by reach
    float above;      // when all but the roots is full grown, as far as the
                      // pass has found
    float most;       // and when the roots noted are, if that is later than
                      // all was thought to be
    float clock;      // the time of the last pixel noted that had one
    float born;       // the time that pixels are taken to have grown at
    float last;       // when all was full grown, as the growing passes found
    // For each root of the first pass, the number made from all that
    // settles how it lies but what is in front, and the one from that, as
    // far up as the root comes; and after the last of them, the same at the
    // end of the pass, for all that branches from them.
    uint32_t sign[KEPT_ROOTS + 1], front[KEPT_ROOTS + 1];
    // When all but the roots was full grown by the time each was launched,
    // in the pass that is drawing them from notes: less than 0 if what is
    // drawn then stays above the ground.
    float then[KEPT_ROOTS];
    uint16_t from[3][KEPT_ROOTS + 1]; // where each root's marks start
    uint16_t mark[KEPT_MARKS];
    float time[KEPT_TIMES];
} laid;

// Notes a mark, of two parts, or a time. If there is no room for it the
// notes are spoilt.
static void note(int high, int low) {
    if (laid.marks < KEPT_MARKS) {
        laid.mark[laid.marks++] = high << 8 | low;
    } else {
        laid.spoilt = true;
    }
}

static void note_time(float t) {
    if (laid.times < KEPT_TIMES) {
        laid.time[laid.times++] = t;
    } else {
        laid.spoilt = true;
    }
}

// The time of the picture for what is being drawn. A plant has two clocks.
// One is its age, the time since it was sown, which all that is underground
// goes by, and whatever else it keeps from year to year. The other is the
// shoot's, which goes back when the shoot dies back and forward again when it
// regrows. While the plant first grows they are the same.
static float when(const struct roots *r) { return r->kept ? r->age : r->now; }

// Whether something that appears at time t is in the picture. A time from
// LATE on is one on the clock that a tree's later roots go by.
static bool due(const struct roots *r, float t) {
    return t < LATE ? t <= when(r) : t - LATE <= r->stage.tree * GROWS_ON;
}

// Notes that a part is full grown at time t. What grows only in a plant's
// last year is noted apart, and only when the plant is measured, and a
// tree's later roots not at all. When all but the roots is full grown is
// kept too, and the notes of the roots say when one is later than all the
// rest was thought to be: a rotting root wears away by that.
static void done_by(struct roots *r, float t) {
    if (r->beyond) {
        if (r->measuring && t > r->over) {
            r->over = t;
        }
    } else if (t < LATE) {
        r->last = t > r->last ? t : r->last;
        if (!laid.inside) {
            laid.above = t > laid.above ? t : laid.above;
        } else if (laid.how == NOTED && !laid.growing && t > laid.most) {
            // A root is full grown later than all was thought to be.
            laid.most = t;
            note(LAST, 0);
            note_time(t);
        }
    }
}

// How far something has grown that begins at time t and takes `span` to reach
// its full size: 0 before it begins, then rising, fast at first and slowing,
// to 1 when it is full grown. A time from LATE on is one on the clock that
// a tree's later roots go by, and so is the span then.
static float grown(struct roots *r, float t, float span) {
    done_by(r, t + span);
    const float now = t < LATE ? when(r) : LATE + r->stage.tree * GROWS_ON;
    const float age = (now - t) / span;
    return age <= 0 ? 0 : age >= 1 ? 1 : age * (2 - age);
}

// Roots keep a pixel clear of each other, so that at this size they stay
// strands and do not run together into grey, and so that they enclose no
// soil. This is where they are, and what else is in their way: a bit for
// each pixel from TAKEN_X across the sheet. It is kept here and not on the
// stack, which it would deepen, so only one picture can be drawn at a time.
//
// Above the ground, where no root goes, it notes what has been drawn in
// front, so that what is drawn afterwards behind it can be hidden there.
#define TAKEN_X 4
static uint8_t taken[H][(W - TAKEN_X + 7) / 8];

static bool taken_at(int x, int y) {
    x -= TAKEN_X;
    return x >= 0 && x < W - TAKEN_X && y >= 0 && y < H && (taken[y][x >> 3] >> (x & 7) & 1);
}

static void take(int x, int y) {
    x -= TAKEN_X;
    if (x >= 0 && x < W - TAKEN_X && y >= 0 && y < H) {
        taken[y][x >> 3] |= 1 << (x & 7);
    }
}

// Notes a pixel at or above the surface as in front. A root that comes
// near enough to it has to keep clear of it.
static void cover(const struct roots *r, int x, int y) {
    const bool was = taken_at(x, y);
    take(x, y);
    if (!was && taken_at(x, y)) {
        const uint32_t sum = mix(x * 256 + y);
        laid.surface += y == r->soil ? sum : 0;
        laid.near += y < r->soil && y >= r->soil - 2 ? sum : 0;
        laid.over += y < r->soil - 2 ? sum : 0;
    }
}

// How far up a root whose highest pixel is in row `shy` can come up against
// what is in front, since it looks three rows above itself: 0 if not at
// all, 1 for the surface, 2 for two rows above that, and 3 for any height.
static int reach(const struct roots *r, int shy) {
    return shy > r->soil + 3 ? 0 : shy > r->soil + 2 ? 1 : shy > r->soil ? 2 : 3;
}

// A number made from what is in front so far, as far up as that, and it.
static uint32_t fronted(int reach) {
    const uint32_t low = reach > 0 ? laid.surface : 0, mid = reach > 1 ? 3 * laid.near : 0;
    return (mix(low + mid + (reach > 2 ? 5 * laid.over : 0)) & ~7u) | reach;
}

// Two numbers from 0 to 255 for each pixel of the sheet, with no pattern to
// them, as the top two bytes of what this returns. What fades, crumbles or
// rots goes pixel by pixel, those with the lowest first numbers first, and
// one sheet gives way to the next in the order of the second.
static uint32_t speck(int x, int y) { return mix(x * 157 + y * 1013 + 1); }

// Plots a pixel: unless it is behind something that has been noted as in
// front of it, or is itself only being noted as in front of what comes
// after, which is done above the ground and plots nothing.
//
// A dying plant wears away, all but the sheet. What is underground rots: the
// roots from their tips inwards, which is to say the last of them to grow
// first, those that grew on in later years before those of the first, and
// last whatever else is there. What is above ground crumbles, and
// sinks towards the ground. And as one plant's sheet gives way to the next's,
// the pixels of the first go one by one, and those of the second come in the
// same order.
static void plot(struct roots *r, int x, int y) {
    const struct stage *s = &r->stage;
    if (r->front) {
        if (y <= r->soil) {
            cover(r, x, y);
        }
        return;
    }
    if (x < 0 || x >= W || y < 0 || y >= H || (r->behind && taken_at(x, y))) {
        return;
    }
    if (r->aloft && y >= r->soil) {
        y = r->soil - 1;
    }
    // Its numbers are those of where it is before it sinks, and are worked
    // out only if something is worn away by them.
    const int row = y;
    if (r->plain) {
    } else if (y > r->soil) {
        // Nothing rots before the plant dies, unless it is of a root that
        // grew on, for which that is not as plain.
        if (s->rot > 0 || (r->rooting && r->born >= LATE)) {
            // How far out along the roots it is: 1 at the tip of a root of
            // the first year, and as much as 2 on one that grew on after.
            const float late = (r->born - LATE) / GROWS_ON;
            const float out = late >= 0 ? 1 + late : r->born < r->last ? r->born / r->last : 1;
            const float tipward = out / (1 + s->tree);
            const float rot = r->rooting ? 2.5f * s->rot - 1.5f * (1 - tipward) : s->rot - 0.5f;
            if (rot > 0 && (int)(speck(x, row) >> 24) < rot * 256) {
                return;
            }
        }
    } else {
        const float fade = s->fade > r->fading ? s->fade : r->fading;
        if (fade > 0 && (int)(speck(x, row) >> 24) < fade * 256) {
            return;
        }
        if (s->slump > 0) {
            y = r->soil - (int)((r->soil - y) * (1 - 0.75f * s->slump) + 0.5f);
        }
    }
    if (s->blend != 0) {
        const int turn = speck(x, row) >> 16 & 255;
        if ((turn < fabsf(s->blend) * 256) == (s->blend > 0)) {
            return;
        }
    }
    r->plot(r->arg, x, y);
}

// A line a pixel or more thick, which grows from (x0, y0) at time t0 to
// reach (x1, y1) at time t1, which is no earlier, at an even pace. One that
// is all underground goes by the plant's age, and one whose times are from
// LATE on by the clock that those are on. On a plant whose stems sag,
// one that starts above the ground stays above it.
static void line(struct roots *r, float t0, float t1, int x0, int y0, int x1, int y1, int width) {
    done_by(r, t1);
    if (r->measuring) {
        // What grows only in the last year is not measured: it has to fit
        // in the room that there is.
        for (int end = 0; end < 2 && !r->beyond; end++) {
            if ((end ? y1 : y0) < r->top) {
                r->top = end ? y1 : y0;
                r->top_x = end ? x1 : x0;
            }
        }
        return;
    }
    const float late = LATE + r->stage.tree * GROWS_ON;
    const float now = t0 >= LATE                                  ? late
                      : r->kept || (y0 > r->soil && y1 > r->soil) ? r->age
                                                                  : r->now;
    // A root with a line in it cannot be drawn from notes.
    laid.live |= r->rooting;
    // Everything but the roots is drawn in the first pass.
    if (r->pass || t0 > now) {
        return;
    }
    const int dx = x1 > x0 ? x1 - x0 : x0 - x1;
    const int dy = y1 > y0 ? y0 - y1 : y1 - y0;
    const int sx = x0 < x1 ? 1 : -1;
    const int sy = y0 < y1 ? 1 : -1;
    const int lo = -((width - 1) / 2), hi = width / 2;
    const int steps = dx > -dy ? dx : -dy;
    // How many of its steps it has taken by now: all of them if it is done.
    const int taken = t1 <= now ? steps : (int)((now - t0) / (t1 - t0) * steps);
    const bool aloft = r->aloft;
    r->aloft = aloft || (r->stage.droop > 0 && y0 < r->soil && !r->plain);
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
    r->aloft = aloft;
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
static const uint8_t letter_w[] = {0x5, 0x5, 0x7, 0x7, 0x5};

// Marks a horizon whose top is at y `top`: a long tick on the depth axis,
// unless it is at the line that the sheet's rulers start from, and its letter
// below that, moved down past any depth tick that it would run into.
static void label(struct roots *r, int top, const uint8_t rows[5]) {
    const int from = r->water ? r->water : r->soil;
    if (top > from) {
        line(r, 0, 0, AXIS_X - 4, top, AXIS_X, top, 1);
    }
    int y = top + 6;
    const int tick = from + TICK * ((y - from + TICK - 2) / TICK);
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

// Draws an oval, as above, and then notes all that is within it as in front
// of what is drawn afterwards, which it hides if that is drawn as behind.
static void front_oval(struct roots *r, int x, int y, int rx, int ry, float t) {
    oval(r, x, y, rx, ry, t);
    r->front = true;
    for (int dy = -ry; dy <= ry; dy++) {
        const int half = span(abs(dy), rx, ry);
        line(r, t, t, x - half, y + dy, x + half, y + dy, 1);
    }
    r->front = false;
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
        const struct lump *made = &r->lump[r->lumps];
        r->lump[r->lumps++] = (struct lump){x, y, wide, high};
        laid.chain = mix(laid.chain + (made->x | made->y << 8 | made->wide << 16) + made->high);
    }
}

// The sheet: a line with ruler ticks above it, and the depth axis down from
// it with its own ticks. The line is the soil surface, or over a pond the
// water's, and then the mud under it has no line here. To the left of
// the axis, where no root goes, each horizon has its letter, the water W, and
// those below the first a longer tick where they begin.
static void sheet(struct roots *r) {
    const int from = r->water ? r->water : r->soil;
    r->plain = r->kept = true;
    line(r, 0, 0, AXIS_X, from, W - 1, from, 1);
    line(r, 0, 0, AXIS_X, from, AXIS_X, H - 1, 1);
    for (int x = AXIS_X + TICK; x < W; x += TICK) {
        line(r, 0, 0, x, from - 2, x, from, 1);
    }
    for (int y = from + TICK; y < H; y += TICK) {
        line(r, 0, 0, AXIS_X - 2, y, AXIS_X, y, 1);
    }
    if (r->water) {
        label(r, r->water, letter_w);
    }
    label(r, r->soil, letter_a);
    if (r->below_b > r->below_a) {
        label(r, r->below_a, letter_b);
    }
    if (r->below_b < H) {
        label(r, r->below_b, letter_c);
    }
    r->plain = r->kept = false;
}

// Notes where the plant was sown: where the seed that its parent shed came
// to rest.
static void sown(struct roots *r, int x, int y) {
    r->sown_x = x;
    r->sown_y = y;
}

// The seed, just under the surface.
static void sow(struct roots *r, int x) {
    sown(r, x, SEED_Y(r));
    line(r, 0, 0, x - 1, SEED_Y(r) - 1, x, SEED_Y(r) - 1, 1);
    line(r, 0, 0, x - 2, SEED_Y(r), x + 1, SEED_Y(r), 1);
    line(r, 0, 0, x - 1, SEED_Y(r) + 1, x, SEED_Y(r) + 1, 1);
}

// Which horizon y is in: 0 for A, 1 for B and 2 for C.
static int zone_at(const struct roots *r, float y) { return (y > r->below_a) + (y > r->below_b); }

static bool inside(const struct box *box, int x, int y) {
    return x >= box->x0 && x <= box->x1 && y >= box->y0 && y <= box->y1;
}

// Keeps roots out of a box, all but those that start in it.
static void reserve(const struct box *box) {
    if (!laid.inside) {
        laid.chain = mix(laid.chain + (box->x0 | box->y0 << 8 | box->x1 << 16 | box->y1 << 24));
    }
    for (int y = box->y0; y <= box->y1; y++) {
        for (int x = box->x0; x <= box->x1; x++) {
            take(x, y);
        }
    }
}

// Reserves the box from (x0, y0) to (x1, y1), for the roots that are called
// for next to start in: something drawn there that they grow out of, or room
// for them to draw apart in.
static void den(struct roots *r, int x0, int y0, int x1, int y1) {
    r->den = (struct box){x0, y0, x1, y1};
    reserve(&r->den);
}

// How many pixels each root got to when it was laid down, which is as far as
// it goes when it is followed again: main roots and laterals apart, each in
// the order in which they grow, which is the same in every pass. A root past
// the end of its list is followed for as long as there is root where it
// would have gone. It is cleared before the first pass: on rare plants a
// later pass follows a root that the one before did not lay, and it is then
// to get nowhere, whatever was drawn before.
#define MAX_MAINS 40
#define MAX_LATERALS 192
static uint8_t reached[MAX_MAINS + MAX_LATERALS];

// Where each main root has got to, in the same order: its last pixel, and
// the one before that.
static uint8_t tips[MAX_MAINS][4];

// The laterals that the main root being followed has put out so far, which
// grow once it has been followed to its end, and after them the branches
// that they put out in their turn: that way no two roots are ever both on
// the stack. No more than this many are kept.
#define MAX_SPROUTS 64
#define ANGLE 40 // an angle is kept in units of 1/ANGLE
static struct sprout {
    // The pixel that it leaves: one of its root's, with those before and
    // after it in `beside`, or one at the edge of what is reserved round a
    // storage root, with only the x of the outline there, third.
    uint8_t x, y, beside[4];
    // The angle it sets off at, its length, when it sets off, and what its
    // random numbers start from.
    int8_t ang;
    uint8_t length;
    float t;
    uint32_t seed;
} sprouts[MAX_SPROUTS];
static uint8_t sprouted;

// How many pixels a lateral has to get to before any of it is drawn, and
// what is kept in place of the length of one that did not: more than any
// root's length.
#define TRIED 5
#define STUMP 255

// What dab() does with a pixel of a root.
enum { TAKEN = 1, SHOWN = 2, TIMED = 4 };

// Notes a pixel of a root, as dab() draws it.
static void note_dab(const struct roots *r, int x, int y, float t, int how) {
    const bool in = x >= 0 && x < W && y >= 0 && y < H;
    const float guess = laid.clock + r->pace;
    laid.shy = in && y < laid.shy ? y : laid.shy;
    laid.shallow = laid.shy < laid.shallow ? laid.shy : laid.shallow;
    const int odd = (how & TAKEN ? 0 : UNTAKEN) | (how & SHOWN ? 0 : UNSHOWN);
    if (!(how & SHOWN) && r->pass) {
        // What is taken after the first pass is in no one's way but roots'.
        return;
    }
    if (how & TIMED) {
        if (!in) {
            note(BORN, 0);
            note_time(t);
        } else {
            if (odd) {
                note(NEXT, odd);
            }
            note(t != guess ? x | OWN : x, y);
            if (t != guess) {
                note_time(t);
            }
            laid.clock = t;
        }
        laid.born = t;
    } else if (in) {
        if (r->born != laid.born) {
            note(BORN, 0);
            note_time(r->born);
            laid.born = r->born;
        }
        const bool same = t == laid.born || !(how & SHOWN);
        note(NEXT, odd | (same ? SAME : DUE));
        note(x, y);
        if (!same) {
            note_time(t);
        }
    }
}

// A pixel of a root, at (x, y), which grew at time t. As `how` says, it is
// taken, so that other roots keep clear of it; it is plotted, once its time
// has come; and its time is the one that it wears away by when the root
// rots, which is otherwise that of the pixel before.
static void dab(struct roots *r, int x, int y, float t, int how) {
    if (how & TAKEN) {
        take(x, y);
    }
    if (how & TIMED) {
        r->born = t;
    }
    if (laid.how == NOTED) {
        note_dab(r, x, y, t, how);
    }
    if (how & SHOWN && due(r, t)) {
        plot(r, x, y);
    }
}

// Draws what one pass noted of the nth root that was launched, at the pace
// given. What the root left behind in the first pass for the rest of it, it
// leaves again: what it took, where its tip got to, if it is a main root,
// and where another may fork from it. Returns the last time by which the
// notes say that it is full grown, or 0.
static float redraw(struct roots *r, int pass, int nth, bool main, float pace) {
    const uint16_t *mark = &laid.mark[laid.from[pass][nth]];
    const uint16_t *const end = &laid.mark[laid.from[pass][nth + 1]];
    const float *time = &laid.time[*mark++ + (pass ? 1 : 0)];
    float clock = 0, born = 0, most = 0;
    int odd = 0;
    if (!pass) {
        if (main && r->mains < MAX_MAINS) {
            uint8_t *const tip = tips[r->mains];
            tip[0] = mark[0] >> 8;
            tip[1] = mark[0] & 255;
            tip[2] = mark[1] >> 8;
            tip[3] = mark[1] & 255;
        }
        r->mains += main;
        mark += 2;
    }
    while (mark < end) {
        const int x = *mark >> 8 & 127, y = *mark & 255;
        const bool own = *mark++ & OWN << 8;
        if (x == NEXT) {
            odd = y;
        } else if (x == BORN) {
            born = *time++;
        } else if (x == LAST) {
            most = *time++;
            r->last = most > r->last ? most : r->last;
        } else if (x == BOX) {
            reserve(&(struct box){y, mark[0] & 255, mark[0] >> 8, mark[1]});
            mark += 2;
        } else if (x == FORK) {
            r->fork[y] = (struct fork){mark[0] >> 8,
                                       mark[0] & 255,
                                       {mark[1] >> 8, mark[1] & 255, mark[2] >> 8, mark[2] & 255},
                                       true,
                                       *time++};
            mark += 3;
        } else {
            float shows = born;
            if (odd & DUE) {
                shows = *time++;
            } else if (!(odd & SAME)) {
                const float guess = clock + pace;
                clock = born = shows = own ? *time++ : guess;
            }
            if (!pass && !(odd & UNTAKEN)) {
                take(x, y);
            }
            r->born = born;
            if (!(odd & UNSHOWN) && due(r, shows)) {
                plot(r, x, y);
            }
            odd = 0;
        }
    }
    return most;
}

// Draws a root that is launched, the nth of the pass, from the notes of it,
// if `sign`, the number made from all that settles how it lies, is what it
// was when the notes were made: but only what the first pass noted, since
// what branches from it lies as it does only if all the main roots do. For
// when that is known, it keeps what the pixels noted later are to be
// plotted with. Otherwise nothing more is plotted in this pass, and the
// roots have to be laid afresh. Says whether the root is to be laid now,
// as one with a line in it is in the first pass.
static bool repeat(struct roots *r, int nth, int level, uint32_t sign) {
    const bool plain = !r->front && !r->behind && !r->plain && r->fading == 0;
    const bool same = nth < laid.expect && laid.sign[nth] == sign &&
                      (laid.front[nth] & ~LIVE) == fronted(laid.front[nth] & 3);
    if (laid.broken || !same || !plain) {
        laid.broken = true;
        r->plot = nothing;
        return false;
    }
    laid.then[nth] = r->aloft ? -laid.above : laid.above;
    if (laid.front[nth] & LIVE) {
        return !level;
    }
    redraw(r, 0, nth, !level, r->pace);
    return false;
}

// Draws the rest of the roots from the notes, what the later passes noted,
// once the first pass is over and all was as it was when they were made.
static void repeat_rest(struct roots *r) {
    const float last = r->last;
    // If a later pass did not launch the roots that the first did, which
    // of its roots is which is not known: then nothing is, unless they are
    // all plotted alike.
    const bool even = laid.roots[1] == laid.roots[0] && laid.roots[2] == laid.roots[0];
    for (int nth = 1; nth < laid.expect && !even; nth++) {
        laid.broken |= laid.then[nth] != laid.then[0];
    }
    if (laid.broken) {
        r->plot = nothing;
        return;
    }
    r->kept = r->rooting = true;
    for (int pass = 1; pass < 3; pass++) {
        float most = 0;
        for (int nth = 0; nth < laid.roots[pass]; nth++) {
            // All is full grown when all but the roots was by then, or
            // when the roots before it in the pass were, if that is later.
            const float then = laid.then[even ? nth : 0], above = then < 0 ? -then : then;
            r->aloft = then < 0;
            r->last = most > above ? most : above;
            // The first of its times is the pace of its root.
            const float pace = laid.time[laid.mark[laid.from[pass][nth]]];
            const float later = redraw(r, pass, nth, false, pace);
            most = later > most ? later : most;
        }
    }
    r->kept = r->rooting = r->aloft = false;
    r->last = last;
}

// A number made from all that settles how a root that is launched lies, but
// the roots that are there already and what is in front: what it is launched
// with, the numbers that it rolls with, its habit, what it starts in and
// beside, where it is asked to note a place to fork from, and all that has
// been reserved by now.
static uint32_t bits(float f) {
    const union {
        float f;
        uint32_t u;
    } as = {f};
    return as.u;
}
static uint32_t fold(uint32_t sign, uint32_t with) { return (sign ^ with) * 16777619u; }
static uint32_t signature(const struct roots *r, float x, float y, float ang, float length,
                          float t0, int level, uint32_t seed) {
    // The habit as so many numbers: kept off the stack, which is deep here.
    static union {
        struct habit habit;
        float part[sizeof(struct habit) / sizeof(float)];
    } as;
    const struct box *in = &r->start;
    const uint8_t *by = r->beside;
    uint32_t sign = laid.chain ^ seed;
    sign = fold(fold(fold(fold(fold(sign, bits(x)), bits(y)), bits(ang)), bits(length)), bits(t0));
    sign = fold(sign, in->x0 | in->y0 << 8 | in->x1 << 16 | (uint32_t)in->y1 << 24);
    sign = fold(sign, by[0] | by[1] << 8 | by[2] << 16 | (uint32_t)by[3] << 24);
    sign = fold(sign, level | r->solid << 4 | r->aside << 5 | r->sinkers << 6 | r->girth << 8);
    as.habit = r->habit;
    for (unsigned i = 0; i < sizeof(as.part) / sizeof(float); i++) {
        sign = fold(sign, bits(as.part[i]));
    }
    for (int i = 0; i < ASKED; i++) {
        sign = fold(sign, r->fork_at[i] | r->fork_slot[i] << 8);
    }
    return mix(sign);
}

// The steepest angle from straight down at which a root may head upwards,
// and how far under the surface it has to stay.
#define UPWARDS 2.4f
#define SHALLOWEST 10

// The eight ways to step from a pixel to the next, in order round it from
// straight down, by way of the right.
static const int8_t ways[8][2] = {{0, 1},  {1, 1},   {1, 0},  {1, -1},
                                  {0, -1}, {-1, -1}, {-1, 0}, {-1, 1}};

// Which of the ways is nearest to the direction (dx, dy), which is not 0.
static int way_to(int dx, int dy) {
    const int x = abs(dx) * 2 < abs(dy) ? 0 : dx > 0 ? 1 : -1;
    const int y = abs(dy) * 2 < abs(dx) ? 0 : dy > 0 ? 1 : -1;
    int way = 0;
    while (ways[way][0] != x || ways[way][1] != y) {
        way++;
    }
    return way;
}

// Where a root has got to.
struct pen {
    uint8_t x, y;   // its last pixel
    uint8_t px, py; // and the one before
    struct box box; // what it started in or on, until it is clear of it
    bool solid;     // whether that is reserved, or only what it branched from
    uint8_t top;    // the highest row it may go to
    int8_t lean;    // which way round it turns first when it cannot go on
    // The pixels of the root it branched from on either side of where it
    // left, which are not its own.
    uint8_t beside[4];
};

// Whether a root may go to (x, y): only if nothing is there, nor beside it but
// the root's own last two pixels and what it started in.
static bool vacant(const struct pen *pen, int x, int y) {
    if (taken_at(x, y)) {
        return false;
    }
    for (int j = y - 1; j <= y + 1; j++) {
        for (int i = x - 1; i <= x + 1; i++) {
            if (taken_at(i, j) && !(i == pen->x && j == pen->y) &&
                !(i == pen->px && j == pen->py) && !inside(&pen->box, i, j)) {
                return false;
            }
        }
    }
    return true;
}

// Whether a root that came from the pen's last pixel to (x, y) could go on
// from there, the given way or to either side of it.
static bool open_ahead(const struct pen *pen, int x, int y, int way) {
    const struct pen next = {.x = x, .y = y, .px = pen->x, .py = pen->y, .box = NOWHERE};
    for (int turn = -1; turn <= 1; turn++) {
        const int8_t *go = ways[(way + turn) & 7];
        if (vacant(&next, x + go[0], y + go[1])) {
            return true;
        }
    }
    return false;
}

// What a root is doing as it moves on: being laid down; being followed
// again where it was laid down before; or only being tried, to see whether
// it gets far enough to be worth drawing.
enum { LAY, FOLLOW, TRY };

// Moves a root on by a pixel, which it reaches at time t and plots from then
// on: the given way if it can, or else, if it has three tries, one of the ways
// to either side of that, the lower first, and then only to where it could go
// on from. Says whether it could. A root that is being followed again goes
// where it went before, which is where there is a root, and plots nothing;
// nor does one that is only being tried, which leaves no trace.
//
// A root passes freely through what is reserved for it to start in, and may
// run along beside that; once it is clear, it may not come back. The first
// pixel of a branch may be beside pixels that are beside the one it leaves,
// and no others: that way it cannot close a loop either.
static bool advance(struct roots *r, struct pen *pen, int way, int tries, int mode, float t) {
    const bool follow = mode == FOLLOW;
    const int down = ways[(way + 1) & 7][1] - ways[(way + 7) & 7][1];
    const int turn = down > 0 || (down == 0 && pen->lean > 0) ? 1 : 7;
    for (int i = 0; i < tries; i++) {
        const int tried = (way + (i == 0 ? 0 : i == 1 ? turn : 8 - turn)) & 7;
        const int8_t *go = ways[tried];
        const int x = pen->x + go[0], y = pen->y + go[1];
        if (x < EDGE_LEFT || x > EDGE_RIGHT || y > EDGE_BOTTOM) {
            // It does not turn aside from an edge of the sheet: one that is
            // heading over it is cut off there.
            if (i == 0) {
                return false;
            }
            continue;
        }
        if (y < pen->top) {
            continue;
        }
        const bool within = pen->solid && inside(&pen->box, x, y);
        if ((x == pen->px && y == pen->py) || (x == pen->beside[0] && y == pen->beside[1]) ||
            (x == pen->beside[2] && y == pen->beside[3])) {
            continue;
        }
        if (!within && (follow ? !taken_at(x, y) : !vacant(pen, x, y) || touching(r, x, y, 0))) {
            continue;
        }
        if (!within && !follow && tries > 2 && !open_ahead(pen, x, y, tried)) {
            continue;
        }
        if (mode == LAY) {
            done_by(r, t);
            dab(r, x, y, t, TAKEN | SHOWN | TIMED);
        }
        pen->px = pen->x;
        pen->py = pen->y;
        pen->x = x;
        pen->y = y;
        if (!within && (!pen->solid || x < pen->box.x0 - 1 || x > pen->box.x1 + 1 ||
                        y < pen->box.y0 - 1 || y > pen->box.y1 + 1)) {
            pen->box = NOWHERE;
        }
        return true;
    }
    return false;
}

// A pen at (x, y) for something that branches from the root there, which
// may not go up to where a seed is, just under the surface.
static struct pen branch(const struct roots *r, int x, int y) {
    return (struct pen){.x = x,
                        .y = y,
                        .px = x,
                        .py = y,
                        .box = {x - 1, y - 1, x + 1, y + 1},
                        .top = SEED_Y(r) + 3};
}

// A twig on a root: from the root's pixel at (x, y) it sets off the given
// way, which is across the root, at time t, at the pace of its root. It is
// one to four pixels long, mostly one or two, and may curl at its second
// pixel and again at its fourth; `bits` settles which. A twig of more than
// two pixels has a spur of one pixel at its second.
static void twig(struct roots *r, int x, int y, int way, uint32_t bits, float t) {
    struct pen pen = branch(r, x, y);
    const int length = (bits & 7) < 2 ? 1 : (bits & 7) < 5 ? 2 : (bits & 7) < 7 ? 3 : 4;
    const int curl = (bits & 0x18) == 0 ? 0 : bits & 0x20 ? 1 : 7;
    int made = 0, spur_x = 0, spur_y = 0;
    for (int i = 1; i <= length; i++) {
        if (i == 2 || i == 4) {
            way = (way + curl) & 7;
        }
        if (!advance(r, &pen, way, i == 1 ? 2 : 1, LAY, t + i * r->pace)) {
            break;
        }
        made = i;
        if (i == 2) {
            spur_x = pen.x;
            spur_y = pen.y;
        }
    }
    if (made > 2) {
        pen = branch(r, spur_x, spur_y);
        advance(r, &pen, (way + (bits & 0x40 ? 2 : 6)) & 7, 1, LAY, t + 3 * r->pace);
    }
}

// A nodule on a root: two pixels under the root's pixel at (x, y), the one
// straight below it and the one next to that, back the way the root came
// from, which with the root make a dot two pixels square. They appear at
// time t.
static void nodule(struct roots *r, int x, int y, int back, float t) {
    struct pen pen = branch(r, x, y);
    if (advance(r, &pen, 0, 1, LAY, t)) {
        pen.box = (struct box){x - 1, y - 1, x + 1, y + 1};
        advance(r, &pen, back > 0 ? 2 : 6, 1, LAY, t);
    }
}

// Notes a lateral for the root being followed to put out, if there is room
// for another.
static void sprout(int x, int y, const uint8_t beside[4], float ang, float length, float t,
                   uint32_t seed) {
    if (sprouted < MAX_SPROUTS) {
        struct sprout *to = &sprouts[sprouted++];
        to->x = x;
        to->y = y;
        for (int i = 0; i < 4; i++) {
            to->beside[i] = beside ? beside[i] : 0;
        }
        to->ang = nearest(ANGLE * ang);
        to->length = nearest(length);
        to->t = t;
        to->seed = seed;
    }
}

// A root that starts at time t0 and grows from (x, y) at angle ang (0 is
// straight down), a pixel in every r->pace units of time, branching as it
// goes, but not above the ground. Its heading changes a little at every few
// pixels, so that it bends smoothly on the whole, but the line itself is
// kinked: every so often it jogs a pixel to one side of where it is heading,
// or back. It never heads upwards, and it is cut off where it leaves the
// sheet. It slides round any tuber in its way.
//
// It is one pixel wide, and goes on pixel by pixel, keeping a pixel clear of
// every other root: where it cannot go on the way it is heading it steps
// aside if it can, and ends if it cannot. If it starts in the box that
// r->start says, it goes through that freely.
//
// A plant's roots are drawn in three passes, so that its main roots have the
// run of the soil before anything else is in their way, and their laterals
// before the twigs. In the first, a main root is laid down bare. In the
// second it is followed again, as far as it got, and puts out laterals, to
// either side by turns, which grow once it has been followed to its end; one
// that does not get past its first few pixels is not drawn at all. On some
// plants a lateral puts out branches of its own in the same way, which grow
// after all the laterals of its main root, and may head upwards, as nothing
// else does. In the third pass all of them are followed again and put out
// twigs: short spurs across them, to either side by turns, but on the
// outside of a bend, also where a lateral would have left if it had been
// drawn; and on a plant that has nodules, those. All of these are fewer in
// the lower horizons, and none are above the ground. On a plant whose twigs
// are late, each waits, after the root has passed, for that fraction of the
// time that is left until the plant is full grown.
//
// What settles a root's course and where it branches is the same in every
// pass, so that it can be followed again. Its twigs and nodules, which only
// the last pass draws, have random numbers of their own.
//
// A main root can be asked to note a few places along it, for other
// roots to fork from afterwards.
//
// A storage root is drawn in outline where it is stout, and swells with age.
// All of it is reserved, and a little way round it. Its laterals leave from
// the edge of that, and each that is drawn is joined to the outline. Where it
// has thinned to nothing, it goes on as any root.
//
// The lower horizons are harder going. A root may not get into one at all: a
// lateral then bends away along the top of it and soon ends, and a main root
// stops. In one, a root wanders less and runs straighter down, in the C
// horizon most of all, unless it is stiff.
static void grow_root(struct roots *r, float x, float y, float ang, float length, int level,
                      float t0) {
    const struct habit *h = &r->habit;
    const float step = level == 0 ? 3.0f : 2.0f;
    const float pull = level == 0 ? h->plumb : h->droop;
    // Only a lateral's branch may head upwards.
    const float steepest = level == 2 ? UPWARDS : 1.5f;
    const int n = (int)(length / step);
    const bool follow = r->pass > (level ? 1 : 0);
    const float pace = r->pace;
    // Where this root's length in pixels is kept, if there is room, and how
    // many it has got to so far.
    const int which = level ? MAX_MAINS + r->laterals++ : r->mains++;
    uint8_t *const most =
        which < (level ? MAX_MAINS + MAX_LATERALS : MAX_MAINS) ? &reached[which] : 0;
    int steps = 0;
    // A lateral is only tried at first, and its pixels held back: if it is
    // stopped before it has TRIED of them, or is to be shorter than that,
    // none of it is drawn, so that it leaves no stump. That is noted in place
    // of its length, for when it is followed again; without room to note it,
    // it is drawn from the start.
    const bool trying = level && most && !follow;
    uint8_t held[TRIED][2];
    if (follow && most && *most == STUMP) {
        return;
    }
    if (most && !follow) {
        *most = trying ? STUMP : 0;
    }
    // Each root meets the horizons a little above or below their ticks, so
    // that they show as a change of texture and not as a line.
    const float shift = uniform(r, -5, 5);
    int zone = zone_at(r, y + shift);
    int end = n;
    bool turned = false;
    float curve = 0, t = t0;
    // The sides that the next lateral and the next twig leave on.
    int side = either_side(r), flip = either_side(r);
    // How far the line is to one side of its heading.
    int jog = 0;
    // How many pixels there are for something to branch from, and how many
    // there were when the last lateral did, on either side and on each, the
    // last lateral that was drawn, and the last twig.
    int sites = 0, lateral = 0, drawn = 0, last = 0, near[2] = {-6, -6};
    // What the random numbers for its twigs and nodules start from.
    uint32_t fur = mix(~r->rng);
    // When a nodule formed, counted likewise, and where: it is drawn three
    // pixels later, so that it never sits at the tip.
    int budded = -4, bud_x = 0, bud_y = 0, bud_back = 0;
    // Half the width of a storage root at (x, y), full grown and as it is
    // now. It starts with a shoulder.
    float girth = level == 0 ? h->stout * 0.6f : 0;
    float swollen = girth ? girth * grown(r, t0, SWELL) : 0;

    struct pen pen = {.x = nearest(x), .y = nearest(y), .box = r->start, .solid = r->solid};
    for (int i = 0; i < 4; i++) {
        pen.beside[i] = r->beside[i];
    }
    int back_x = pen.x, back_y = pen.y;
    const bool stout = level ? level == 1 && r->sinkers : r->solid;
    uint8_t *const tip = !level && which < MAX_MAINS ? tips[which] : 0;
    for (int k = 0; tip && k < 4; k++) {
        tip[k] = k % 2 ? pen.y : pen.x;
    }
    pen.px = pen.x;
    pen.py = pen.y;
    // It may not go above the ground. One that may head upwards stays well
    // below the surface, clear of what the plant has there, and any other
    // can step no more than a little above where it starts.
    const int top = r->soil + (level == 2 ? SHALLOWEST : 2);
    pen.top = pen.y < top ? pen.y : level < 2 && pen.y - 2 > top ? pen.y - 2 : top;
    pen.lean = ang < 0 ? -1 : 1;
    if (!follow && !girth) {
        dab(r, pen.x, pen.y, t0,
            TIMED | (inside(&pen.box, pen.x, pen.y) ? 0 : TAKEN) | (r->aside ? 0 : SHOWN));
    }
    if (swollen >= 1) {
        segment(r, t0, t0, x - swollen, y, x + swollen, y, 1);
    }
    for (int i = 0; i < end; i++) {
        curve = 0.6f * curve + uniform(r, -h->wander, h->wander) * (1 - 0.3f * zone);
        ang = (ang + curve) * pull * (1 - 0.075f * zone * (1 - h->stiff));
        if (turned) {
            ang += (copysignf(1.5f, ang) - ang) * 0.5f;
        }
        if (fabsf(ang) > steepest) {
            ang = copysignf(steepest, ang);
        }
        float nx = x + step * sine(ang);
        float ny = y + step * cosine(ang);

        const int next_zone = zone_at(r, ny + shift);
        const float entry = next_zone == 2 ? h->subsoil : (1 + h->subsoil) / 2;
        if (next_zone > zone && !turned && !chance(r, level ? entry / 2 : entry)) {
            if (level == 0) {
                return;
            }
            turned = true;
            end = i + between(r, 3, 5);
        } else if (!turned) {
            zone = next_zone;
        }
        // Turn aside, a little at a time, from a lump in the way: of where
        // it is heading, of the way there, or of the pixel that is.
        bool over = false;
        for (int turns = 0;; turns++) {
            const struct lump *lump = touching(r, nx, ny, girth);
            if (!lump) {
                lump = touching(r, (x + nx) / 2, (y + ny) / 2, girth);
            }
            if (!lump) {
                lump = touching(r, nearest(nx), nearest(ny), girth);
            }
            if (!lump) {
                break;
            }
            if (turns == 6) {
                return;
            }
            // Over it, for a root that is above it, which can go level at
            // the most and does not jog there, and else round the side that
            // the root is on.
            ang += y < lump->y - lump->high ? copysignf(0.3f, ang) : x < lump->x ? -0.3f : 0.3f;
            if (y < lump->y - lump->high) {
                over = true;
                if (fabsf(ang) > PI / 2) {
                    ang = copysignf(PI / 2, ang);
                }
            }
            nx = x + step * sine(ang);
            ny = y + step * cosine(ang);
        }
        if (ny < y - 0.5f && level < 2) {
            return;
        }
        // One whose course takes it off the sheet goes no further than this
        // step, which is drawn as far as the edge.
        const bool leaving =
            nx < EDGE_LEFT - 0.5f || nx > EDGE_RIGHT + 0.5f || ny > EDGE_BOTTOM + 0.5f;
        // The A horizon is where roots branch most.
        const float branching = h->branching * (1.2f - 0.3f * zone);
        if (chance(r, h->kink)) {
            jog = between(r, -1, 1);
        }
        if (over) {
            jog = 0;
        }

        // `thick` is 1 where the root starts and 0 once it has thinned out.
        const float done = (i + 1) / (float)n;
        const float thick = done < h->taper ? 1 - done / h->taper : 0;
        const float new_girth = level == 0 ? h->stout * thick * (2 - thick) : 0;
        if (girth >= 1 || new_girth >= 1) {
            // The stout part of a storage root: both sides at once, so that
            // the outline is always closed, or a thread until it swells.
            const float new_swollen = new_girth * grown(r, t + step * pace, SWELL);
            r->born = t;
            if (swollen >= 1 || new_swollen >= 1) {
                segment(r, t, t, x - swollen, y, nx - new_swollen, ny, 1);
                segment(r, t, t, x + swollen, y, nx + new_swollen, ny, 1);
            } else {
                segment(r, t, t + step * pace, x, y, nx, ny, 1);
            }
            // What is reserved goes a little way below it, where the next
            // part of it will be, unless this is the last.
            const float wide = (girth > new_girth ? girth : new_girth) + 1;
            const struct box body = {nearest((x < nx ? x : nx) - wide), nearest(y),
                                     nearest((x > nx ? x : nx) + wide),
                                     nearest(ny) + (new_girth >= 1 ? 2 : 0)};
            reserve(&body);
            if (laid.how == NOTED && !r->pass) {
                note(BOX, body.x0);
                note(body.x1, body.y0);
                note(0, body.y1);
            }
            // Where the root bends, the boxes of its parts can leave a pixel
            // out at one side between two that are reserved: it is reserved
            // too, so that a lateral cannot close it in.
            for (int row = body.y0 - 2; row < body.y1; row++) {
                for (int k = 0; k < 6; k++) {
                    const int col = k < 3 ? body.x0 + k : body.x1 + 3 - k;
                    if (taken_at(col, row - 1) && taken_at(col, row + 1)) {
                        dab(r, col, row, 0, TAKEN);
                    }
                }
            }
            t += step * pace;
            // A lateral waits until the root has swelled out to where it
            // begins.
            if (i > 0 && y > r->soil + 3 && new_girth >= 1 && chance(r, branching)) {
                side = chance(r, 0.8f) ? -side : side;
                const float scale = uniform(r, 0.6f, 1);
                const float lean = uniform(r, 0.85f, 1.15f);
                const uint32_t seed = next(r);
                if (r->pass) {
                    // It leaves from the edge of what is reserved here, and
                    // where the outline is on its way there is noted.
                    const uint8_t edge[4] = {0, 0, nearest(nx + side * new_girth), 0};
                    sprout(side > 0 ? body.x1 : body.x0, nearest(ny), edge,
                           ang + side * h->spread * lean,
                           h->reach * (1 - h->profile * done) * scale, t + SWELL, seed);
                }
            }
            x = nx;
            y = ny;
            girth = new_girth >= 1 ? new_girth : 0;
            swollen = new_swollen;
            // Where it thins out, the rest of it grows from its tip.
            pen.x = pen.px = nearest(x);
            pen.y = pen.py = nearest(y);
            pen.box = body;
            pen.solid = true;
            continue;
        }

        // The pen goes to where the root is heading, or a pixel to one side
        // of that: across, for a root going down, and up or down, for one
        // nearer level.
        const bool steep = fabsf(ang) < 0.8f;
        const int to_x = nearest(nx) + (steep ? jog : 0), to_y = nearest(ny) + (steep ? 0 : jog);
        for (int moves = 0; moves < 5 && (pen.x != to_x || pen.y != to_y); moves++) {
            // The last four pixels: the one before the one before last, the
            // one before last, the last, and the one that it moves on to.
            const int older_x = back_x, older_y = back_y;
            const int from_x = pen.px, from_y = pen.py;
            const int at_x = pen.x, at_y = pen.y;
            if (follow && most && steps == *most) {
                return;
            }
            const bool hold = trying && steps < TRIED;
            if (!advance(r, &pen, way_to(to_x - pen.x, to_y - pen.y), 3,
                         hold     ? TRY
                         : follow ? FOLLOW
                                  : LAY,
                         t + pace)) {
                return;
            }
            t += pace;
            if (tip) {
                tip[0] = pen.x;
                tip[1] = pen.y;
                tip[2] = at_x;
                tip[3] = at_y;
            }
            // The main roots that leave the foot of a tree thicken as its
            // trunk does, and so do a pine's sinkers: so many of the first
            // pixels of each are two wide, the second being beside the line
            // and not in the way of anything.
            if (stout && !follow && !hold && steps < r->girth) {
                dab(r, pen.x + (pen.y != at_y), pen.y + (pen.y == at_y), t, SHOWN);
            }
            if (hold) {
                // Not back beside where it has been, which is not yet in
                // the way of anything.
                for (int k = 0; k < steps - 2; k++) {
                    if (abs(pen.x - held[k][0]) <= 1 && abs(pen.y - held[k][1]) <= 1) {
                        return;
                    }
                }
                held[steps][0] = pen.x;
                held[steps][1] = pen.y;
                // Once it has got far enough, what was held back is drawn.
                if (steps == TRIED - 1) {
                    done_by(r, t);
                }
                for (int k = 0; k < TRIED && steps == TRIED - 1; k++) {
                    const float then = t - (TRIED - 1 - k) * pace;
                    dab(r, held[k][0], held[k][1], then, TAKEN | SHOWN | TIMED);
                    if (stout && k < r->girth) {
                        dab(r, held[k][0] + 1, held[k][1], then, SHOWN);
                    }
                    *most = TRIED;
                }
            }
            steps++;
            if (most && !follow && !hold) {
                *most = steps;
            }
            back_x = from_x;
            back_y = from_y;
            if (inside(&pen.box, at_x, at_y)) {
                continue;
            }
            // Something may branch from the last pixel, or the one before,
            // if it is under the ground.
            sites++;
            if (sites == budded + 3) {
                nodule(r, bud_x, bud_y, bud_back, t + 60);
            }
            for (int k = 0; k < ASKED; k++) {
                if (level == 0 && sites > 1 && sites == r->fork_at[k]) {
                    // Another main root is to fork from here: nothing else
                    // leaves this one beside it.
                    r->fork[r->fork_slot[k]] =
                        (struct fork){at_x, at_y, {from_x, from_y, pen.x, pen.y}, true, t};
                    lateral = drawn = last = sites;
                    if (laid.how == NOTED && !r->pass) {
                        note(FORK, r->fork_slot[k]);
                        note(at_x, at_y);
                        note(from_x, from_y);
                        note(pen.x, pen.y);
                        note_time(t);
                    }
                }
            }
            if (sites < 3 || turned || from_y < r->soil + 2) {
                continue;
            }
            if ((level == 0 || (level == 1 && h->again && steps > TRIED)) && at_y > r->soil + 2 &&
                sites >= lateral + 3 && chance(r, level ? h->again : branching * 0.5f)) {
                // A lateral, at an angle to its main root, on the other side
                // from the last one, mostly, and not too close under the last
                // one on its own side, or there is none; nor is there one
                // too short to be drawn. A lateral's own branches are
                // shorter than it is, there are none on the first of it,
                // which may not be drawn, and one that would set off too
                // steeply upwards leaves on the other side.
                side = chance(r, 0.8f) ? -side : side;
                if (sites < near[side > 0] + 6) {
                    side = -side;
                }
                const float scale = uniform(r, 0.6f, 1);
                const float lean = uniform(r, 0.85f, 1.15f);
                const uint32_t seed = next(r);
                const float reach =
                    (level ? length * 0.6f : h->reach * (1 - h->profile * done)) * scale;
                const bool room = sites >= near[side > 0] + 6 && reach >= TRIED + 1;
                if (room) {
                    lateral = near[side > 0] = sites;
                }
                if (room && r->pass) {
                    // By the last pass it is known whether it was drawn.
                    const int nth = r->first + sprouted;
                    if (sprouted < MAX_SPROUTS &&
                        (nth >= MAX_LATERALS || reached[MAX_MAINS + nth] != STUMP)) {
                        drawn = sites;
                    }
                    const uint8_t beside[4] = {from_x, from_y, pen.x, pen.y};
                    const float out = h->spread * lean, to = ang + side * out;
                    sprout(at_x, at_y, beside,
                           fabsf(to) < (level ? UPWARDS : 1.5f) ? to
                           : level                              ? ang - side * out
                                                                : copysignf(1.5f, to),
                           reach, t, seed);
                }
            }
            if (r->pass < 2) {
                continue;
            }
            // Twigs and nodules have random numbers of their own, apart from
            // those that settle the root's course.
            const uint32_t course = r->rng;
            r->rng = fur;
            if (level == 1 && at_y < r->soil + 34 && sites >= last + 4 && pen.y == at_y &&
                h->nodule && chance(r, h->nodule)) {
                // A nodule, on a level stretch of an upper lateral.
                last = sites + 2;
                budded = sites;
                bud_x = at_x;
                bud_y = at_y;
                bud_back = at_x - pen.x;
            }
            // A twig, across the root, from the pixel before last: by now it
            // is known that no lateral that was drawn leaves from beside it,
            // with which it might be mistaken when the lateral is followed
            // again.
            if (sites > last + 2 && sites > drawn + 2 && sites != budded &&
                chance(r, h->twig * (1 - 0.25f * zone))) {
                last = sites - 1;
                flip = chance(r, 0.8f) ? -flip : flip;
                // In the crook of a bend it would not show: there it leaves
                // on the outside of the bend.
                int across = way_to(at_x - older_x, at_y - older_y) + 2 * flip;
                const int out_x = from_x + ways[across & 7][0];
                const int out_y = from_y + ways[across & 7][1];
                if (abs(out_x - at_x) + abs(out_y - at_y) < 2 ||
                    abs(out_x - older_x) + abs(out_y - older_y) < 2) {
                    across += 4;
                }
                twig(r, from_x, from_y, across & 7, next(r),
                     t + h->late * (r->full > t ? r->full - t : 0));
            }
            fur = r->rng;
            r->rng = course;
        }
        if (leaving) {
            return;
        }
        // If the pen has had to step aside, the root goes on from there.
        x = nx + pen.x - to_x;
        y = ny + pen.y - to_y;
    }
}

// Grows a root and all that branches from it, as above, once r->start and
// r->beside are set for it. Roots have random numbers of their own, each root
// its own, scrambled so that no two roots' run alike, so that the shoot comes
// out the same whatever they do, and a root the same in every pass. A root
// grows at such a pace that it and its laterals are full grown when the shoot
// is, and not long before; one of a tree's later roots, that it is full
// grown when the tree is. They go by the plant's age, like all that is
// underground.
//
// In a pass that notes the roots, where this one's marks start is noted, and
// in one that draws them from notes it is drawn from them, if it is a root
// that is noted.
static void launch(struct roots *r, float x, float y, float ang, float length, int level,
                   float t0) {
    const uint32_t above = r->rng;
    const bool kept = r->kept;
    r->rng = r->under;
    const uint32_t seed = next(r);
    r->under = r->rng;
    r->rng = mix(seed);
    r->kept = r->rooting = true;
    const float by = t0 < LATE ? r->full : LATE + GROWS_ON;
    const float pace = (by - t0) / (length + (level ? 0 : r->habit.reach));
    r->pace = pace > 1 ? pace : 1;
    // Which root of the pass it is, and if the roots are noted, or drawn
    // from notes, the number made from all that settles how it lies.
    const int root = laid.nth < KEPT_ROOTS ? laid.nth++ : KEPT_ROOTS;
    const uint32_t sign =
        laid.how == GROWN || r->pass ? 0 : signature(r, x, y, ang, length, t0, level, seed);
    laid.inside = true;
    if (laid.how == NOTED && root < KEPT_ROOTS) {
        laid.from[r->pass][root] = laid.marks;
        note(laid.times >> 8, laid.times & 255);
        if (!r->pass) {
            const bool plain = !r->front && !r->behind && !r->plain && r->fading == 0;
            laid.spoilt |= !plain;
            laid.sign[root] = sign;
            laid.shy = H - 1;
            laid.live = false;
            note(0, 0);
            note(0, 0);
        } else {
            note_time(r->pace);
        }
        laid.clock = laid.born = -1e30f;
    } else if (laid.how == NOTED) {
        laid.spoilt = true;
    }
    // One with the habit of a lateral waits for the pass that laterals grow
    // in. A main root's laterals grow after it, and their branches after
    // them.
    sprouted = 0;
    r->first = r->laterals + (level ? 1 : 0);
    if (laid.how == REPEATED ? repeat(r, root, level, sign) : level <= r->pass) {
        grow_root(r, x, y, ang, length, level, t0);
    }
    if (laid.how == NOTED && !r->pass && root < KEPT_ROOTS && !laid.spoilt) {
        uint16_t *const mark = &laid.mark[laid.from[0][root]];
        laid.front[root] = fronted(reach(r, laid.shy)) | (laid.live ? LIVE : 0);
        if (laid.live) {
            // A root with a line in it is laid each time: of what the
            // first pass did with it, nothing is kept.
            laid.marks = laid.from[0][root] + 3;
            laid.times = mark[0];
        } else if (!level && r->mains <= MAX_MAINS) {
            // Where its tip got to, for when it is drawn from the notes.
            const uint8_t *const tip = tips[r->mains - 1];
            mark[1] = tip[0] << 8 | tip[1];
            mark[2] = tip[2] << 8 | tip[3];
        }
    }
    const int laterals = level ? 0 : sprouted;
    for (int i = 0; i < sprouted; i++) {
        // Its first pixel may touch what is next to the pixel it leaves:
        // its root, or what is reserved round a storage root.
        const struct sprout *from = &sprouts[i];
        const int nth = r->first + i;
        r->start = (struct box){from->x - 1, from->y - 1, from->x + 1, from->y + 1};
        r->solid = false;
        r->aside = !from->beside[0];
        for (int k = 0; k < 4; k++) {
            r->beside[k] = from->beside[k];
        }
        r->rng = mix(from->seed);
        grow_root(r, from->x, from->y, (float)from->ang / ANGLE, from->length, i < laterals ? 1 : 2,
                  from->t);
        // One from the side of a storage root is joined to its outline, once
        // it is known to be drawn.
        if (r->aside && r->pass == 1 &&
            (nth >= MAX_LATERALS || reached[MAX_MAINS + nth] != STUMP)) {
            for (int at = from->x; at != from->beside[2]; at += at < from->beside[2] ? 1 : -1) {
                dab(r, at, from->y, from->t, SHOWN);
            }
        }
    }
    laid.inside = false;
    r->aside = false;
    for (int k = 0; k < ASKED; k++) {
        r->fork_at[k] = 0;
    }
    r->kept = kept;
    r->rooting = false;
    r->rng = above;
}

// Whether the roots are left out: when only the shoot is being measured,
// when they have rotted away, and when the plant is drawn as it is sown, in
// place of the one before it.
static bool rootless(const struct roots *r) {
    return r->measuring || r->stage.rot >= 1.5f || r->stage.blend < 0;
}

// A root from (x, y), which starts in the box last reserved for roots to
// start in, if it is in it.
static void root(struct roots *r, float x, float y, float ang, float length, int level, float t0) {
    if (rootless(r)) {
        return;
    }
    r->start = r->den;
    r->solid = true;
    r->beside[0] = r->beside[2] = 0;
    for (int k = 0; k < ASKED; k++) {
        if (r->fork_at[k]) {
            r->fork[r->fork_slot[k]].made = false;
        }
    }
    launch(r, x, y, ang, length, level, t0);
}

// Passes over the random numbers that the next root would have had.
static void pass_over(struct roots *r) {
    const uint32_t above = r->rng;
    r->rng = r->under;
    next(r);
    r->under = r->rng;
    r->rng = above;
}

// Whether a root that forks from the place that a main root noted in the
// given slot can set off to the given side, nearly level: only if the main
// root got so far, and its pixels before and after that place are not on
// that side.
static bool fork_clear(const struct roots *r, int slot, int side) {
    const struct fork *from = &r->fork[slot];
    return from->made && (from->beside[0] - from->x) * side <= 0 &&
           (from->beside[2] - from->x) * side <= 0;
}

// Asks the next main root to note where it is after `after` pixels, in the
// given slot, for another to fork from. A root can be asked this ASKED
// times.
static void ask_fork(struct roots *r, int after, int slot) {
    int k = 0;
    while (k < ASKED - 1 && r->fork_at[k]) {
        k++;
    }
    r->fork_at[k] = after;
    r->fork_slot[k] = slot;
}

// A root that forks from a main root at the place noted in the given slot,
// if that root got so far, `wait` after it did: another main root, for a
// level of 0, or one with the habit of a lateral, for 1.
static void fork_root(struct roots *r, int slot, float ang, float length, int level, float wait) {
    const struct fork from = r->fork[slot];
    if (rootless(r) || !from.made) {
        return;
    }
    r->start = (struct box){from.x - 1, from.y - 1, from.x + 1, from.y + 1};
    r->solid = false;
    for (int i = 0; i < 4; i++) {
        r->beside[i] = from.beside[i];
    }
    launch(r, from.x, from.y, ang, length, level, from.t + wait);
}

// The roots that a plant puts out as it grows on after its first year, if it
// stands at x `mid`: from the tip of each main root that it has so far,
// another main root, up to `reach` long, which grows as the plant does. Each
// goes on away from the plant: down from a tip that is under it, as the
// first, which is the taproot if there is one, goes further; outwards from
// one that is off to the side, and the more nearly level the shallower that
// is. They go on to the edges of the sheet if nothing stops them, and are
// cut off there. They are to lie the same at every stage of the plant's
// life: so `mid` and the numbers that they are rolled with have to be.
static void grow_on(struct roots *r, int mid, float reach) {
    r->aloft = false;
    for (int i = 0, mains = r->mains; i < mains && i < MAX_MAINS && !rootless(r); i++) {
        const uint8_t *tip = tips[i];
        const float across = tip[0] - mid, lean = uniform(r, -0.06f, 0.06f);
        const float ang = 1.5f * across / (fabsf(across) + tip[1] - r->soil + 1);
        r->start = (struct box){tip[0] - 1, tip[1] - 1, tip[0] + 1, tip[1] + 1};
        r->solid = false;
        for (int k = 0; k < 4; k++) {
            r->beside[k] = tip[2 + k % 2];
        }
        launch(r, tip[0], tip[1], ang + lean, i ? reach : reach * 1.4f, 0, LATE + 1);
    }
}

// Turns the direction (*ux, *uy) by a small angle, clockwise on the sheet.
static void turn(float *ux, float *uy, float by) {
    const float x = *ux * (1 - by * by / 2) - *uy * by;
    *uy = *uy * (1 - by * by / 2) + *ux * by;
    *ux = x;
}

// The x that the top of a stalk comes to which is `length` pixels long and
// sets off straight up from x with no bend, as stalk() makes it when the
// plant first stands full grown, whatever it does in other years and when
// it sags. It takes the numbers that the stalk rolls next, and leaves them
// to be rolled again.
static float upright(struct roots *r, float x, int length) {
    const uint32_t rng = r->rng;
    float ux = sine(0), uy = -cosine(0);
    for (int i = 0; i < length; i++) {
        turn(&ux, &uy, uniform(r, -0.05f, 0.05f));
        x += ux;
    }
    r->rng = rng;
    return x;
}

// A number from -amount to amount, to vary a part of the shoot by. A shoot
// that dies back is not the same shoot again when it regrows: the plant is
// rolled for as before, so that its roots and its build are what they were,
// but its leaves and stems are each altered a little, differently every
// year. In a plant's first year, and for one that keeps its shoot, this is 0.
static float varied(struct roots *r, float amount) {
    if (!r->vary) {
        return 0;
    }
    r->vary ^= r->vary << 13;
    r->vary ^= r->vary >> 17;
    r->vary ^= r->vary << 5;
    return amount * ((r->vary >> 8) / 8388608.0f - 1);
}

// The side that a stem which sets off at angle ang (0 is straight up) sags
// to, and how readily, from -1 to 1: the plant's side, fully, if it leans
// that way or stands upright; less the more it leans the other way, not at
// all at `upright`, and beyond that to its own side, fully by twice that.
// So a stem made of several lengths, each of which sets off as the one below
// it has sagged, never changes sides from one moment to the next.
static float sagging(const struct roots *r, float ang, float upright) {
    const float side = ang / upright + r->lean;
    return side < -1 ? -1 : side > 1 ? 1 : side;
}

// How much more a stem that sags to the given side turns, at a pixel of it
// at height y where it is at angle ang: over, until it hangs.
static float sag(const struct roots *r, float y, float ang, float side) {
    if (r->stage.droop <= 0 || y >= r->soil || ang * side > 2.4f) {
        return 0;
    }
    return side * r->stage.droop * 0.12f;
}

// The x that a stem goes on to, which would be to `next`: one that has
// sagged as far as a side of the sheet goes no further.
static float within(const struct roots *r, float next) {
    return r->stage.droop <= 0 ? next : next < 2 ? 2 : next > W - 3 ? W - 3 : next;
}

// The y that a stem goes on to from y, which would be to `next`: one that
// has sagged to the ground lies on it, or on the water if it is over that,
// and so does a trunk that has fallen, which is thicker.
static float rest(const struct roots *r, float y, float next) {
    const float level = r->water && y < r->water ? r->water : r->soil;
    const float ground = level - (r->stage.topple > 0 ? 3 : 1);
    const bool down = r->stage.topple > 0 || (r->stage.droop > 0 && y < r->soil);
    return down && next > ground ? ground : next;
}

// A stem or grass blade growing up from (*x, *y) at angle *ang (0 is straight
// up), turning by bend at each pixel, one pixel per 1.5 units of time from t0.
// Leaves the tip in *x and *y and its direction in *ang, and returns the time
// it gets there. Its lower third thickens with age to `width` pixels. A frond
// has side branches along the part of it beyond `bare`, which grow out to
// r->pinna long at most, less towards the tip; a bare of 1 leaves a plain
// stem. When the plant's stems sag, so does the part of it above the ground.
static float stalk(struct roots *r, float *x, float *y, float *ang, float bend, int length,
                   int width, float bare, float t0) {
    // One that starts at the surface or above it may be shorter than it is
    // rolled for, by as much as the plant says, and differs from year to
    // year: in its length, which is no more than that, its lean and its bend.
    int shown = length;
    if (*y <= r->soil + 1 && !r->kept) {
        *ang += varied(r, 0.12f);
        bend += varied(r, 0.008f);
        shown = length * r->less * (1 - fabsf(varied(r, 0.2f)));
    }
    float ux = sine(*ang), uy = -cosine(*ang);
    float t = t0;
    const float sags = sagging(r, *ang, 0.35f);
    for (int i = 0; i < length; i++) {
        float by = bend + uniform(r, -0.05f, 0.05f);
        if (i >= shown) {
            continue;
        }
        by += sag(r, *y, *ang + by, sags);
        *ang += by;
        turn(&ux, &uy, by);
        const float nx = within(r, *x + ux), ny = rest(r, *y, *y + uy);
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
                const float end_x = nx + branch * (0.454f * ux - side * 0.891f * uy);
                const float end_y = ny + branch * (0.454f * uy + side * 0.891f * ux);
                segment(r, t, t, nx, ny, end_x, end_y, 1);
                // A branch in flower has a knot of flowers at its end. As
                // the plant comes into flower, more of them do.
                if (r->bloom * 16 > ((i * 7 + side * 3) & 15)) {
                    segment(r, t, t, end_x, end_y - 1, end_x + 1, end_y - 1, 1);
                    segment(r, t, t, end_x + 1, end_y, end_x + 1, end_y, 1);
                }
            }
        }
    }
    return t;
}

// What the fall has done to the next thing that a plant sheds, a leaf or a
// branch `length` long at (*x, *y) that points at angle *ang (0 is straight
// up), when the fall of all of them has got as far as `fall`, from 0 to 1.
// They go one after another, in no order of place, each taking three
// quarters of that time: it wilts towards hanging, slowly, comes away and
// drops to the ground, or to the water, at an even pace, drifting outwards
// and turning to lie flat, and there it crumbles. Moves it to where it is
// and returns how much of it has crumbled away: 1 is all of it, and less
// than 0 means that its turn has not come.
static float shed(struct roots *r, float fall, float length, float *x, float *y, float *ang) {
    const float turn = (r->shedding++ * 5 % 8) / 8.0f;
    const float done = (fall - 0.25f * turn) / 0.75f;
    if (done <= 0) {
        return -1;
    }
    // It wilts for four tenths of its time, and no further than its tip can
    // go at a pixel and a half in half a unit of time.
    // (A leaf that points nearly straight up wilts less far, and falls less
    // far to the side, so that which side it points to does not matter.)
    const float side = *ang < -0.25f ? -1 : *ang > 0.25f ? 1 : *ang * 4;
    const float most = 0.9f * AUTUMN / length, hang = 2.1f * side - *ang;
    const float wilt = done < 0.4f ? done * 2.5f : 1;
    *ang += (hang > most ? most : hang < -most ? -most : hang) * wilt;
    if (done > 0.4f) {
        const float drop = done < 0.85f ? (done - 0.4f) / 0.45f : 1;
        const float ground = (r->water && *y < r->water ? r->water : r->soil) - 2;
        if (*y < ground) {
            *y += (ground - *y) * drop;
        }
        *x += 4 * drop * side;
        *ang += (PI / 2 * side - *ang) * drop;
    }
    return done < 0.85f ? 0 : (done - 0.85f) / 0.15f;
}

// A leaf from (x, y) at angle ang (0 is straight up), its midrib turning by
// bend at each pixel: the closed outline of a blade up to `width` pixels
// either side of the midrib, and the first three quarters of the midrib too
// if the blade is wide enough to show it, wider if it has teeth. The blade is
// widest halfway along for a tip of 0, nearer the tip as that rises to 1 and
// nearer the stem as it falls to -1. If leaves are toothed, it is cut in
// towards the midrib at every r->teeth pixels. It opens at time t0 and grows
// from nothing to `length` pixels long, keeping its shape. In autumn it is
// shed, and from when it wilts only its outline is drawn; neither then nor
// on a stem that sags does any of it go under the ground.
static void leaf(struct roots *r, float x, float y, float ang, float bend, int length, float width,
                 float tip, float t0) {
    // It may be shorter than it is rolled for, by as much as the plant says,
    // and differs from year to year in its length and the way it points.
    // and one in eight does not come at all.
    ang += varied(r, 0.2f);
    length = length * r->less * (1 - fabsf(varied(r, 0.2f)));
    if (length < 1 || varied(r, 1) > 0.75f) {
        return;
    }
    const float fading = r->fading;
    const bool aloft = r->aloft;
    const float gone = r->stage.autumn > 0 ? shed(r, r->stage.autumn, length, &x, &y, &ang) : -1;
    if (gone >= 1) {
        return;
    }
    r->fading = gone > fading ? gone : fading;
    r->aloft = aloft || ((gone >= 0 || r->stage.droop > 0) && y <= r->soil + 1);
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
        if (size * width >= (r->teeth ? 3.3f : 2.5f) && i * 4 <= now * 3 && gone < 0) {
            segment(r, t0, t0, x, y, nx, ny, 1);
        }
        lx = nx + half * uy;
        ly = ny - half * ux;
        rx = nx - half * uy;
        ry = ny + half * ux;
        x = nx;
        y = ny;
        if (r->front) {
            // All of the blade is in front, not only its outline.
            segment(r, t0, t0, lx, ly, rx, ry, 1);
        }
    }
    r->fading = fading;
    r->aloft = aloft;
}

// Draws a leaf, as above, and then notes all of it as in front of what is
// drawn afterwards, which it hides if that is drawn as behind.
static void front_leaf(struct roots *r, float x, float y, float ang, float bend, int length,
                       float width, float tip, float t0) {
    const int which = r->shedding;
    const uint32_t vary = r->vary;
    leaf(r, x, y, ang, bend, length, width, tip, t0);
    r->shedding = which;
    r->vary = vary;
    r->front = true;
    leaf(r, x, y, ang, bend, length, width, tip, t0);
    r->front = false;
    // The lines across a blade that slants can leave a pixel out between
    // them, which is one with a pixel of it on both sides, or above and
    // below.
    const int top = r->measuring || r->pass ? r->soil + 1 : nearest(y) - length;
    for (int row = top; row <= r->soil; row++) {
        for (int col = nearest(x) - length; col <= nearest(x) + length; col++) {
            if ((taken_at(col - 1, row) && taken_at(col + 1, row)) ||
                (taken_at(col, row - 1) && taken_at(col, row + 1))) {
                r->front = true;
                plot(r, col, row);
                r->front = false;
            }
        }
    }
}

// How far down from the seed there is room for roots.
static float room(const struct roots *r) { return BOTTOM - SEED_Y(r) - 1; }

// A tuft of `count` main roots from the box that is reserved for them to
// start in, whose bottom row is at y and reaches `across` to either side of
// x. As many as there is room for leave that row two pixels apart, to keep
// clear of each other, and if there are two more, those leave sideways from
// the ends of the row above. The rest, up to as many again, fork from the
// outer ones a few pixels down, and arc out before they turn down. The
// directions of the first are spread by up to `fan`. Each is up to `depth`
// long, the outer ones shorter, but a few of them (one in five, unless
// r->few says otherwise) go further, past the rest: r->past times as far,
// which is half as far again unless a plant sets it. If r->splay is set, the
// outer roots are slower to turn down, so that they run out nearly level:
// the outermost loses that much of the pull on it, and the others less, down
// to none for one in the middle.
//
// They set off one every 3 units of time from t0, to the left and to the
// right by turns, so that neither side has to make way for the other: from
// the middle outwards, each one over the one before it on its side.
//
// If they are `crowded`, they are the roots of a crown, and leave from three
// pixels side by side at (x, y) instead, where they run into each other
// until they have drawn apart; and the first of them, which goes straight
// down, is the seedling's first root, and has a start on the rest.
static void tuft(struct roots *r, int x, int y, int count, int across, bool crowded, float fan,
                 float depth, float t0) {
    const int below = count < across + 1 ? count : across + 1;
    const int beside = count > below + 1 ? 1 : 0, rooted = below + 2 * beside;
    const int spare = count - rooted < rooted ? count - rooted : rooted;
    const int forks = spare < MAX_FORKS ? spare : MAX_FORKS;
    const float plumb = r->habit.plumb;
    float paired = 0;
    for (int i = 0; i < count; i++) {
        // Every root asked for has its rolls, so that the plant above is the
        // same however many of them there is room for.
        const float far = chance(r, r->few) ? r->past : 1;
        const float rolled = depth * uniform(r, 0.6f, 1) * far;
        const float lean = uniform(r, -0.08f, 0.08f);
        // Which of the roots this is, or of the forks, in the order they
        // grow; its place among them counted from the outside, left and
        // right by turns; and which root, counted from the left, it is or
        // is on.
        const int nth = i < rooted ? i : i - rooted;
        const int place = (i < rooted ? rooted : forks) - 1 - nth;
        const int k = place % 2 ? rooted - 1 - place / 2 : place / 2;
        const float f = rooted > 1 ? k / (float)(rooted - 1) * 2 - 1 : 0;
        // The second of a pair is as long as the first, which is the one
        // before it and its match on the other side.
        const float reach = nth && place % 2 == 0 ? paired : rolled;
        paired = reach;
        if (place >= 0) {
            r->habit.plumb = plumb + (1 - plumb) * r->splay * fabsf(f);
        }
        if (i < rooted) {
            const float length = reach * (1 - 0.3f * fabsf(f));
            const bool outer = beside && (k == 0 || k == rooted - 1);
            const float out = fabsf(f * fan) > 1.2f ? fabsf(f * fan) : 1.2f;
            const float ang = (outer ? (k ? out : -out) : f * fan) + lean;
            if (place < forks) {
                ask_fork(r, 3 + (k * 3) % 5, place);
            }
            if (crowded) {
                root(r,
                     x + (f < -0.25f  ? -1
                          : f > 0.25f ? 1
                                      : 0),
                     y, ang, length, 0, i ? t0 + 10 + i * 3 : t0);
            } else if (outer) {
                root(r, x + (k ? across : -across), y - 1, ang, length, 0, t0 + i * 3);
            } else {
                const int at =
                    below > 1 ? nearest((k - beside) * 2.0f * across / (below - 1)) : across;
                root(r, x - across + at, y, ang, length, 0, t0 + i * 3);
            }
        } else if (nth < forks) {
            // A fork leaves to the outside of the root it is on, or to either
            // side of one in the middle, the outer ones more nearly level
            // than the inner ones, so that they do not get in each other's
            // way.
            const int rank = k * 2 + 1 < rooted ? k : rooted - 1 - k;
            const float side = k * 2 + 1 < rooted ? -1 : k * 2 + 1 > rooted ? 1 : lean < 0 ? -1 : 1;
            fork_root(r, place, side * (1.15f - 0.2f * rank + lean), reach * 0.8f, 0, 4);
        }
    }
    r->habit.plumb = plumb;
}

// The roots of a crown: a tuft, as above, from (x, y) under a seed or at the
// base of a stem, with as many roots as one from a row reaching `across` to
// either side would have. There is nothing solid there for them to grow out
// of: first one root goes down, and then the rest leave beside it, in a box
// that is reserved for them to draw apart in, so that the crown darkens as
// they crowd out of it. The first sets off at time t0.
static void crown(struct roots *r, int x, int y, int count, int across, float fan, float depth,
                  float t0) {
    den(r, x - across - 2, y, x + across + 2, y + across + 2);
    tuft(r, x, y, count, across, true, fan, depth, t0);
}

// A taproot under the seed at x: a neck `neck` deep, which grows down from
// time t0 as a thread and thickens to two pixels with age, and from the end
// of it a main root of the given length, which sets off at angle ang.
static void taproot(struct roots *r, int x, int neck, float ang, float length, float t0) {
    const int y = SEED_Y(r) + 2;
    r->kept = true;
    line(r, t0, t0 + neck - 1, x - 1, y, x - 1, y + neck - 1,
         1 + (int)(grown(r, t0, THICKEN) + 0.5f));
    r->kept = false;
    den(r, x - 1, y, x, y + neck);
    root(r, ang < 0 ? x - 1 : x, y + neck - 1, ang, length, 0, t0 + neck);
}

// A length of stem from (x0, y0) to (x1, y1), which is at angle ang (0 is
// straight up) and grows from time t0 to t1: a line `width` pixels thick.
// One as thick as a trunk, 4 pixels or more, has an outline too, closed at
// both ends, with a stroke of bark up the middle, which is what is left of
// it when the tree is dead.
static void bole(struct roots *r, float t0, float t1, float x0, float y0, float x1, float y1,
                 float ang, int width) {
    // A live trunk is filled in. When a tree has died, that goes, pixel by
    // pixel, as its first branches drop.
    const float fading = r->fading, bare = r->stage.drop * 3;
    r->fading = width < 4 || bare < fading ? fading : bare;
    segment(r, t0, t1, x0, y0, x1, y1, width);
    r->fading = fading;
    if (width < 4) {
        return;
    }
    const float half = (width - 1) / 2.0f, px = half * cosine(ang), py = half * sine(ang);
    const float dx = x1 - x0, dy = y1 - y0;
    for (int side = -1; side <= 1; side += 2) {
        segment(r, t0, t1, x0 + side * px, y0 + side * py, x1 + side * px, y1 + side * py, 1);
    }
    segment(r, t0, t0, x0 - px, y0 - py, x0 + px, y0 + py, 1);
    segment(r, t1, t1, x1 - px, y1 - py, x1 + px, y1 + py, 1);
    segment(r, t1, t1, x0 + 0.3f * dx, y0 + 0.3f * dy, x0 + 0.7f * dx, y0 + 0.7f * dy, 1);
}

// One straight joint of a stem, `length` pixels from (*x, *y) at angle ang (0
// is straight up), growing one pixel per 1.5 units of time from t and
// thickening with age to `width` pixels. Leaves its top in *x and *y, and
// the last pixel that it has got to by now in r->tip_x and r->tip_y, and
// returns the time it is done. When the plant's stems sag, one above the
// ground leans over a little, but a stem breaks a third of the way up the
// shoot, or where it leaves the water if it stands in that: the joints from
// there up fall over together, until they hang or lie. If that much stem is
// longer than the room there is for it to fall in, it breaks into two pieces
// or more, as long as each other and short enough, which fall to one side
// and the other by turns, and fold up. No joint leans past a side of the
// sheet, and what has broken off at the water lies on the water.
static float joint(struct roots *r, float *x, float *y, float ang, int length, int width, float t) {
    const float droop = r->stage.droop;
    const float top = r->water ? r->tall - r->soil + r->water : 0.65f * r->tall;
    if (r->vary && !r->kept) {
        // It differs from year to year in its lean and its length.
        ang += varied(r, 0.05f);
        length -= (int)(length * fabsf(varied(r, 0.15f)));
    }
    if (*x != r->joint_x || *y != r->joint_y) {
        // It does not go on from the last one: it is the first of a stem,
        // which falls to one side, in lengths that the sheet has room for.
        r->stem = 0;
        r->side = sagging(r, ang, 0.35f);
        const float lean = 0.2f * (r->tall - top) + 8;
        const float room = (r->side > 0 ? W - *x : *x) - lean;
        r->piece = top / (1 + (int)(top / (room > 8 ? room : 8)));
    }
    const float up = r->stem - r->tall + top;
    if (droop > 0 && *y < r->soil) {
        const float over = droop * (up < 0 ? 0.2f : 3.2f);
        const float way = up < 0 || (int)(up / r->piece) % 2 == 0 ? r->side : -r->side;
        ang += way * (over < 2.6f ? over : 2.6f);
    }
    r->stem += length;
    const float nx = within(r, *x + length * sine(ang));
    float ny = rest(r, *y, *y - length * cosine(ang));
    if (r->water && up >= 0 && droop > 0 && ny > r->water - 1) {
        // What has broken off at the water lies on it, though the stem
        // under it leans, and so ends a little lower than the surface.
        ny = r->water - 1;
    }
    const float done = t + length * 1.5f;
    bole(r, t, done, *x, *y, nx, ny, ang, 1 + (int)((width - 1) * grown(r, t, THICKEN) + 0.5f));
    if (due(r, t)) {
        // As line() counts the steps that it has taken.
        const int dx = nearest(nx) - nearest(*x), dy = nearest(ny) - nearest(*y);
        const int steps = abs(dx) > abs(dy) ? abs(dx) : abs(dy);
        const int taken = due(r, done) ? steps : (int)((when(r) - t) / (done - t) * steps);
        r->tip_x = nearest(*x) + (steps ? (float)dx * taken / steps : 0);
        r->tip_y = nearest(*y) + (steps ? (float)dy * taken / steps : 0);
    }
    r->joint_x = *x = nx;
    r->joint_y = *y = ny;
    return done;
}

// Something that a plant lets go of at (x, y) when the wind has blown for
// `leaves`, if what it leaves is there by time t. A seed with DOWNY on it is
// a pixel on its head until then; after that it lifts and drifts off to the
// right, wavering, a pixel under a tick of down. A puff of DUST, a spore,
// does the same, as one pixel that is not seen until it goes. A WINGED seed
// spins down as it drifts, and a BEAN drops straight; each is two pixels
// side by side. They are followed until they are off the sheet or on the
// ground, or the water.
enum { DOWNY, DUST_PUFF, WINGED, BEAN };
static void adrift(struct roots *r, float t, int x, int y, float leaves, int which, int how) {
    static const float rise[] = {-0.5f, -0.4f, 1.2f, 2}, across[] = {4, 3, 2.5f, 0};
    const float gone = r->stage.wind - leaves, waver = how == BEAN ? 0 : gone < 2 ? gone / 2 : 1;
    if (due(r, t)) {
        // It is still until it leaves, a little before which is soon enough
        // to look again, and from then on it moves.
        const float leaving = r->stage.age - gone - 0.01f;
        r->until = gone > 0 ? 0 : leaving < r->until ? leaving : r->until;
    }
    if (gone <= 0) {
        if (how == DOWNY) {
            line(r, t, t, x, y, x, y, 1);
        }
        return;
    }
    const int to_x = nearest(x + across[how] * gone + 2 * waver * sine(1.3f * gone + which));
    const int to_y = nearest(y + rise[how] * gone + 1.5f * waver * sine(0.9f * gone + 2 * which));
    if (to_x < W && to_y > 0 && to_y < (r->water ? r->water : r->soil) - 1) {
        line(r, t, t, to_x, to_y - (how == DOWNY), to_x + (how >= WINGED), to_y, 1);
    }
}

// How far the plant's stand at full growth has got, for something that moves
// as it goes on.
static float stand_of(struct roots *r) {
    r->astir |= r->stage.summer < 1;
    return r->stage.summer;
}

// Says that something drawn stays as it is until the stand has got as far as
// `to`, if it has not yet: it is looked at again a little before then.
static void holds(struct roots *r, float to) {
    const struct stage *s = &r->stage;
    if (to >= s->summer && s->summer < 1) {
        const float then = s->age + s->rest * (to - s->summer) / (1 - s->summer) - 0.02f;
        r->until = then < r->until ? then : r->until;
    }
}

// A stem's sag when the plant's stems have sagged by `droop`, if it bears
// seeds with down: it stands until they have blown away, and then sags the
// faster.
static float standing(float droop) { return droop < 0.6f ? 0 : (droop - 0.6f) * 2.5f; }

// Marks what is drawn from here on as growing only in the plant's last
// year, of two or more, and returns the time at which it starts, by the
// shoot's clock, which is when the rest of the shoot is full grown. In the
// other years that time never comes.
static float later(struct roots *r) {
    r->beyond = true;
    return r->measuring ? r->last : r->stage.last ? r->full : 1e9f;
}

// A single pixel.
static void dot(struct roots *r, float t, int x, int y) { line(r, t, t, x, y, x, y, 1); }

// The habit of a plant with a taproot that goes on into the C horizon, and
// long laterals to both sides of it.
static void taprooted(struct roots *r) {
    struct habit *h = &r->habit;
    h->wander = uniform(r, 0.03f, 0.16f);
    h->kink = 0.5f;
    h->plumb = uniform(r, 0.75f, 0.9f);
    h->droop = uniform(r, 0.9f, 0.975f);
    h->branching = uniform(r, 0.5f, 0.85f);
    h->twig = uniform(r, 0.7f, 0.9f);
    h->spread = uniform(r, 0.9f, 1.45f);
    h->reach = uniform(r, 14, 30);
    h->profile = uniform(r, -0.3f, 0.9f);
    h->taper = uniform(r, 0.3f, 0.9f);
    h->subsoil = 1;
}

// The habit of a plant with a long taproot whose laterals are short.
static void deep_rooted(struct roots *r) {
    struct habit *h = &r->habit;
    h->wander = uniform(r, 0.02f, 0.07f);
    h->kink = 0.5f;
    h->plumb = uniform(r, 0.75f, 0.85f);
    h->droop = uniform(r, 0.9f, 0.97f);
    h->branching = uniform(r, 0.45f, 0.75f);
    h->twig = uniform(r, 0.6f, 0.85f);
    h->spread = uniform(r, 1.0f, 1.4f);
    h->reach = uniform(r, 9, 18);
    h->profile = uniform(r, 0, 0.5f);
    h->taper = uniform(r, 0.7f, 1);
    h->subsoil = 1;
}

// The habit of a plant with fine main roots of much the same size, with short
// laterals, few of which get into the C horizon.
static void fibrous(struct roots *r) {
    struct habit *h = &r->habit;
    h->wander = uniform(r, 0.02f, 0.09f);
    h->kink = 0.5f;
    h->twig = uniform(r, 0.65f, 0.9f);
    h->plumb = uniform(r, 0.86f, 0.95f);
    h->droop = 0.9f;
    h->branching = uniform(r, 0.25f, 0.5f);
    h->spread = uniform(r, 0.7f, 1.3f);
    h->reach = uniform(r, 4, 11);
    h->profile = uniform(r, -0.5f, 0.5f);
    h->taper = 0.5f;
    h->subsoil = uniform(r, 0.5f, 0.9f);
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
// for `length` pixels, or as far as it can and stay clear of the ground. The
// plant's seed falls from the middle of the last pod drawn.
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
    r->head_x = nearest(x);
    r->head_y = nearest(y) + (length < room ? length : room) / 2;
    // When the plant has stood full grown for a while its pods drop their
    // beans, one after another, which fall to the ground.
    for (int bean = 0; bean < 2 && 4 + bean * 5 < room; bean++) {
        adrift(r, flowers + 24, nearest(x), nearest(y) + 4 + bean * 5, 2 + bean * 2 + reach % 3,
               bean, BEAN);
    }
}

// A bush bean, from seed to bearing. Its roots are a bushy mass with no one
// root the main one: a tuft that spreads wide in the topsoil, several of whose
// roots wander on down, all with laterals that branch, on the upper ones of
// which a few nodules form in time. The stem comes up in a hook, carrying the
// two halves of the seed, thick and curved like kidneys, and straightens; the
// halves open, and a pair of heart-shaped leaves opens above them. The halves
// shrivel and drop. The stem goes on, with three leaves of three leaflets, one
// to a joint on alternate sides and the last at its top. Then the first pair
// of leaves withers away too, and into the space left under the others two or
// three long pods hang from the stem, each where a flower was.
static void bean(struct roots *r) {
    fibrous(r);
    r->habit.wander = uniform(r, 0.06f, 0.14f);
    r->habit.plumb = uniform(r, 0.88f, 0.94f);
    r->habit.droop = 0.97f;
    r->habit.branching = uniform(r, 0.5f, 0.8f);
    r->habit.again = 0.15f;
    r->habit.spread = 1.2f;
    r->habit.reach = uniform(r, 8, 16);
    r->habit.subsoil = 1;
    r->habit.nodule = 0.25f;
    r->splay = 0.8f;

    float x = between(r, 28, 40), y = r->soil + 1, ang = 0;
    sow(r, x);
    const int count = between(r, 9, 13);
    const float deep = uniform(r, 0.7f, 1) * room(r);
    const float fan = uniform(r, 1, 1.3f);
    crown(r, x, SEED_Y(r) + 2, count, 2, fan, deep, 1);

    // The first of the stem: as it is now, hooked over at its tip until it
    // straightens, and as it will be, which is where the rest grows from.
    const int tall = between(r, 6, 8), hook = either_side(r);
    const float straight = grown(r, 10, 24);
    const int now = !due(r, 4) ? 0 : due(r, 4 + tall * 1.5f) ? tall : (int)((when(r) - 4) / 1.5f);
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

// An acorn with its middle at (x, y), there from the start: a nut in outline,
// split along its middle, with a dark cup on its blunt end, which is to the
// given side.
static void acorn(struct roots *r, int x, int y, int side) {
    oval(r, x, y, 3, 2, 0);
    line(r, 0, 0, x - side * 4, y, x - side, y, 1);
    line(r, 0, 0, x - side, y - 1, x - side, y + 1, 1);
    line(r, 0, 0, x + side, y, x + side * 3, y, 1);
}

// An oak, from acorn to sapling. The acorn, which is there from the start,
// lies just under the surface: a nut in outline, split along its middle, with
// a dark cup on its blunt end. A short stem comes up from its pointed end
// with two or three big leaves with wavy lobes: the seedling. Then the stem
// goes on up as a trunk, in joints that thicken, with a branch at each on
// alternate sides, the lower ones longer, each ending in a lobed leaf or two,
// like the top of the trunk: an open, uneven crown. The seedling's leaves
// wither away under it. Below, a mat of roots spreads just under the surface,
// wider than the crown: level roots from both sides of the acorn, each with
// another forking from it, and short laterals that branch. A taproot goes
// deep, with only a few short laterals on its way, and near the bottom two
// roots fork from it and spread out level, with laterals of their own: a
// fan.
//
// That is its first year. Its leaves fall in the autumn, and in the years
// after it grows on into a tree, in the room that the sapling had: the trunk
// thickens, the branches grow on outwards and fork, and the leaves are drawn
// as one, the scalloped outline of a crown round all the branches, which
// comes in each spring and goes each autumn. The roots grow on too: from
// the tip of every main root another goes on, down from the taproot and
// outwards from the rest, to the edges of the sheet, and the roots that
// leave the acorn thicken. When it dies its trunk is left in outline, its
// branches drop and it falls.
static void oak(struct roots *r) {
    struct habit *h = &r->habit;
    h->wander = uniform(r, 0.03f, 0.07f);
    h->kink = 0.5f;
    h->plumb = 0.8f;
    h->droop = 0.95f;
    h->branching = uniform(r, 0.15f, 0.3f);
    h->twig = uniform(r, 0.6f, 0.85f);
    h->spread = 1.2f;
    h->reach = uniform(r, 5, 9);
    h->taper = 1;
    h->subsoil = 1;
    r->girth = r->stage.tree * 12;

    const int side = either_side(r), nut = between(r, 30, 38), deep = SEED_Y(r);
    sown(r, nut, deep);
    acorn(r, nut, deep, side);
    r->way = side;
    den(r, nut - 4, deep - 2, nut + 4, deep + 2);
    const float reach = uniform(r, 0.85f, 1) * room(r);
    const float low = uniform(r, 0.74f, 0.8f), lower = uniform(r, 0.86f, 0.92f);
    ask_fork(r, reach * low, 0);
    ask_fork(r, reach * lower, 1);
    root(r, nut + side * 3, deep + 1, uniform(r, -0.08f, 0.08f), reach, 0, 1);
    // The fan, and then the mat: level roots with many laterals.
    h->plumb = 0.985f;
    h->branching = 1;
    h->reach = uniform(r, 7, 12);
    for (int i = 0; i < 2; i++) {
        const float span = uniform(r, 16, 26);
        fork_root(r, i, (i ? -side : side) * uniform(r, 1.2f, 1.4f), span, 0, 2);
    }
    h->reach = uniform(r, 8, 12);
    h->again = 0.2f;
    for (int i = 0; i < 4; i++) {
        const float out = i % 2 ? -1 : 1;
        const float span = uniform(r, 26, 36), fork = uniform(r, 18, 28);
        ask_fork(r, between(r, 4, 7), 2 + i);
        root(r, nut + out * 4, deep - 1 + i / 2 * 2, out * uniform(r, 1.4f, 1.5f), span, 0,
             8 + i * 10);
        fork_root(r, 2 + i, out * uniform(r, 1, 1.2f), fork, 0, 6);
    }

    // The seedling: its stem, which thickens again once it is a trunk, and
    // its leaves, which wither once the crown is growing. A dead tree's
    // trunk falls over, towards the wider side of the sheet, and none of
    // what it drops goes under the ground.
    const struct stage *s = &r->stage;
    const bool sapling = s->year == 0;
    const int stout = (int)(3 * s->tree + 0.5f);
    float x = nut + side * 3, y = deep - 1, ang = uniform(r, -0.04f, 0.04f);
    const float foot_x = x, foot_y = y;
    const int rise = between(r, 10, 12);
    ang += (x < W / 2 ? 1.45f : -1.45f) * s->topple;
    r->aloft = s->drop > 0;
    float t = joint(r, &x, &y, ang, rise, 2 + stout + (stout > 0), 6);
    const float withers = t + 60;
    bole(r, withers, withers, foot_x, foot_y, x, y, ang,
         2 + stout + (int)(grown(r, withers, 60) + 0.5f));
    r->teeth = 4;
    r->notch = 0.6f;
    const int length = between(r, 16, 20);
    const float width = uniform(r, 4.2f, 5), left = 1 - grown(r, withers, 30);
    for (int leaves = between(r, 2, 3), i = 0; i < leaves; i++) {
        const float out = i == 2 ? 0 : (i ? -side : side) * uniform(r, 0.9f, 1.2f);
        if ((length - 2 * i) * left > 3 && sapling) {
            leaf(r, x, y, ang + out, out * 0.02f, nearest((length - 2 * i) * left), width * left,
                 0.4f, t + i * 10);
        }
    }
    // The trunk above that, and the crown: a branch at each joint, and two
    // twigs at the top. A sapling's end in leaves. A tree's grow on, and
    // fork, and it is noted how far the tips of them reach; the branches of a
    // dead tree drop one by one.
    r->teeth = 3;
    const int joints = between(r, 3, 4);
    float left_x = x, right_x = x, top_y = y, low_y = y;
    for (int i = 0; i <= joints; i++) {
        const float out = i % 2 ? -side : side;
        if (i < joints) {
            t = joint(r, &x, &y, ang, between(r, 5, 6), 2 + (stout * (4 - i) + 2) / 4, t + 16);
            ang += uniform(r, -0.1f, 0.1f);
            low_y = i ? low_y : y;
        }
        for (int twig = 0; twig < (i < joints ? 1 : 2); twig++) {
            float bx = x, by = y;
            float lean = i < joints ? out * uniform(r, 0.9f, 1.2f) : (twig ? 0.6f : -0.6f);
            const int span = i < joints ? between(r, 8, 11) - 2 * i : between(r, 2, 3);
            r->fading = s->drop > 0 ? shed(r, s->drop, span + 12, &bx, &by, &lean) : 0;
            const float tip =
                stalk(r, &bx, &by, &lean, -out * 0.04f, span, 1 + (s->tree > 0.4f), 1, t + 4);
            // It grows on outwards, as far as the sheet has room for.
            const float on = lean + copysignf(0.4f * s->tree, lean);
            const float across = (on > 0 ? W - 6 - bx : bx - 5) / fabsf(sine(on));
            const float up = cosine(on) > 0.25f ? (by - 4) / cosine(on) : across;
            const float room = ((across < up ? across : up) - 4) / 1.4f;
            const float most = s->tree * (i < joints ? 17 - 3 * i : 7);
            const float more = most < room ? most : room;
            const float end_x = bx + more * sine(on), end_y = by - more * cosine(on);
            for (int fork = -1; fork <= 1 && more >= 1; fork++) {
                const float to = on + fork * 0.7f, far = fork ? more * 0.5f : 0;
                const float fork_x = end_x + far * sine(to), fork_y = end_y - far * cosine(to);
                segment(r, 0, 0, fork ? end_x : bx, fork ? end_y : by, fork_x, fork_y, 1);
                left_x = fork_x < left_x ? fork_x : left_x;
                right_x = fork_x > right_x ? fork_x : right_x;
                top_y = fork_y < top_y ? fork_y : top_y;
            }
            left_x = bx < left_x ? bx : left_x;
            right_x = bx > right_x ? bx : right_x;
            top_y = by < top_y ? by : top_y;
            r->fading = 0;
            const int first = between(r, 7, 9);
            if (sapling) {
                leaf(r, bx, by, lean, 0, first, 2.8f, 0.3f, tip);
            }
            if (i < joints - 1) {
                const int size = between(r, 6, 8);
                const float to = lean - out * uniform(r, 1, 1.3f);
                if (sapling) {
                    leaf(r, bx, by, to, 0, size, 2.6f, 0.3f, tip + 6);
                }
            }
        }
    }
    // A tree's leaves are drawn as one: the outline of its crown, round all
    // its branches, with a scalloped edge. It comes in the spring and goes
    // in the autumn, pixel by pixel.
    const float leafy = sapling ? 0 : s->spring * (1 - s->autumn);
    if (leafy > 0) {
        const float top = top_y < 4 ? 1 : top_y - 3;
        const float mid_x = (left_x + right_x) / 2, mid_y = (top + low_y) / 2;
        const float wide = (right_x - left_x) / 2 + 4, high = (low_y - top) / 2;
        float from_x = 0, from_y = 0;
        r->fading = 1 - leafy;
        for (int k = 0; k <= 72; k++) {
            const float round = k * (2 * PI / 72);
            const float bump = 1 - 0.2f * fabsf(sine(5.5f * round));
            float to_x = mid_x + wide * bump * sine(round);
            float to_y = mid_y - high * bump * cosine(round);
            to_x = to_x < 1 ? 1 : to_x > W - 2 ? W - 2 : to_x;
            if (k) {
                segment(r, 0, 0, from_x, from_y, to_x, to_y, 1);
            }
            from_x = to_x;
            from_y = to_y;
        }
        r->fading = 0;
    }
    grow_on(r, nut, 44);
}

// How far along one axis a line has got after `steps` pixels in a direction
// whose part along this axis is d and whose longer part is `longer`.
static int along(int steps, int d, int longer) {
    return (steps * d + (d > 0 ? longer / 2 : -(longer / 2))) / longer;
}

// A sunflower: a tall, thick stem in joints, with a big leaf at each on
// alternate sides, nodding a little at the top. A bud rides up on the tip of
// the stem, and once that is full grown opens into the head: a round disc of
// seeds ringed with sixteen rays. Below, a dense fan of roots fills the
// topsoil, the outer ones running out nearly level, with laterals that hang
// from them and branch, and most of them go on far down; a second lot of
// roots from the crown, short ones, fills the topsoil between those. They
// meander and are not kinked. The soil is low on the sheet to leave room.
// When the plant has stood full grown for a while, its head nods.
static void sunflower(struct roots *r) {
    taprooted(r);
    r->habit.kink = 0;
    r->habit.wander *= 1.5f;
    r->habit.plumb = uniform(r, 0.88f, 0.94f);
    r->habit.droop = 0.8f;
    r->habit.branching = 0.5f + 0.5f * r->habit.branching;
    r->habit.again = 0.15f;
    r->habit.spread = 1.2f;
    r->habit.reach = uniform(r, 16, 26);
    r->habit.profile = uniform(r, 0.3f, 0.7f);
    r->few = 0.8f;
    r->past = 1.5f;
    r->splay = 0.9f;

    float x = between(r, 28, 40), y = r->soil + 1, ang = uniform(r, -0.04f, 0.04f);
    sow(r, x);
    const int count = between(r, 16, 20), fine = between(r, 14, 18);
    const float reach = uniform(r, 0.55f, 0.7f) * room(r);
    const float fan = uniform(r, 1.2f, 1.4f);
    const float shallow = uniform(r, 18, 28);
    crown(r, x, SEED_Y(r) + 2, count, 6, fan, reach, 1);
    // A second lot of roots from the crown, short ones, which come later
    // and fill the topsoil between the others.
    r->few = 0;
    tuft(r, x, SEED_Y(r) + 2, fine, 6, true, 1.45f, shallow, 30);

    const int joints = between(r, 4, 5);
    const int length = between(r, 11, 15);
    const float width = uniform(r, 3, 3.8f);
    float side = either_side(r);
    float t = 6;
    // As the seeds ripen, while it stands full grown, the head nods: the
    // last joint bows over to the wider side, and the head hangs from it.
    const float nod = r->lean * 1.3f * stand_of(r);
    for (int i = 0; i < joints; i++) {
        t = joint(r, &x, &y, i < joints - 1 ? ang : ang + nod, between(r, 8, 9), i < 2 ? 3 : 2, t);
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
    const int head_x = nearest(r->tip_x + (disc + 1) * sine(nod));
    const int head_y = nearest(r->tip_y - (disc + 1) * cosine(nod));
    r->head_x = head_x;
    r->head_y = head_y;
    // On a stem that has fallen, none of it goes under the ground.
    r->aloft = r->stage.droop > 0;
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
    r->aloft = false;
}

// A dandelion: a long taproot, with laterals all along it that leave it
// nearly level and branch again, which forks low down into two or three,
// under a flat rosette of leaves with toothed edges and a thin stalk on
// which the clock swells: a ball of seeds drawn as rings of dots round the
// tip of the stalk, some of which may then blow away.
static void dandelion(struct roots *r) {
    deep_rooted(r);
    r->habit.branching = uniform(r, 0.7f, 1);
    r->habit.reach = uniform(r, 16, 26);
    r->habit.again = 0.3f;
    r->habit.spread = uniform(r, 1.3f, 1.5f);
    r->habit.droop = 0.985f;

    float x = between(r, 28, 40), y = r->soil + 1, ang = 0;
    sow(r, x);
    const float reach = uniform(r, 0.8f, 1) * room(r);
    const float high = uniform(r, 0.4f, 0.55f), low = uniform(r, 0.55f, 0.7f);
    const float to = either_side(r);
    ask_fork(r, reach * high, 0);
    ask_fork(r, reach * low, 1);
    taproot(r, x, 5, uniform(r, -0.08f, 0.08f), reach, 1);
    fork_root(r, 0, to * uniform(r, 0.7f, 1), reach * 0.5f, 0, 2);
    if (chance(r, 0.6f)) {
        fork_root(r, 1, -to * uniform(r, 0.7f, 1), reach * 0.35f, 0, 2);
    }

    r->stage.droop = standing(r->stage.droop);
    // Where it stands, for the roots that grow on, which are not to shift
    // as its stem does.
    const float stands = upright(r, x, 4);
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

    const float crown_x = x, crown_y = y;
    ang = uniform(r, -0.15f, 0.15f);
    t = stalk(r, &x, &y, &ang, -ang * 0.03f, between(r, 20, 26), 1, 1, t + 14);
    // The clock is rings of 8 and 16 seeds round the tip of the stalk: each
    // seed is one of these places, mirrored and transposed. The outer seeds
    // on one side may have come loose by the time it is full grown. After
    // that the wind takes them all, those first and then the rest one or two
    // at a time, in no order of place, until only the knob that they sat on
    // is left; in the plant's last year one seed falls from there too, to
    // where the next plant is sown.
    static const int8_t seeds[5][2] = {{3, 0}, {2, 2}, {5, 0}, {5, 2}, {4, 4}};
    const float puff = grown(r, t, 24);
    const int clock_x = nearest(x), clock_y = nearest(y);
    const bool blown = chance(r, 0.4f) && grown(r, t + 34, 1) > 0;
    // On a stalk that has sagged to the ground, none of it goes under.
    r->aloft = r->stage.droop > 0;
    if (puff > 0) {
        line(r, t, t, clock_x - 1, clock_y, clock_x + 1, clock_y, 1);
        line(r, t, t, clock_x, clock_y - 1, clock_x, clock_y + 1, 1);
    }
    for (int i = 0; i < 20 && puff > 0; i++) {
        const int dx = nearest((i & 1 ? -1 : 1) * seeds[i / 4][0] * puff);
        const int dy = nearest((i & 2 ? -1 : 1) * seeds[i / 4][1] * puff);
        if (blown && i >= 8 && dx > 0) {
            adrift(r, t, clock_x + dx + 4 + i % 5, clock_y + dy - 1 - i % 3, 0.5f, i, DOWNY);
            continue;
        }
        adrift(r, t, clock_x + dx, clock_y + dy, 1 + 11 * (i * 14 % 40) / 40.0f, i, DOWNY);
        adrift(r, t, clock_x + dy, clock_y + dx, 1 + 11 * ((i * 14 + 7) % 40) / 40.0f, i + 20,
               DOWNY);
    }
    r->aloft = false;
    r->head_x = clock_x;
    r->head_y = clock_y;
    // The rosette is bigger every year: two more leaves for each, to either
    // side, longer than the shorter ones that it had.
    const uint32_t first = r->rng;
    for (int more = 0; more < 2 * r->stage.year; more++) {
        const float out = 1.25f - 0.2f * (more / 2) + uniform(r, -0.08f, 0.08f);
        leaf(r, crown_x, crown_y, more % 2 ? -out : out, more % 2 ? 0.015f : -0.015f,
             length - 3 - 2 * (more / 2), width, 0.5f, 14 + more * 6);
    }
    // Its roots grow on as they were rolled for in its first year, when it
    // had no more of these: so they keep their course from year to year.
    r->rng = first;
    grow_on(r, stands, 18);
}

// Plants with storage organs.

// A carrot: a stout storage root drawn in outline, which is only the top of
// the root: below it the root goes on thin, and forks into two, which go
// down apart. Long laterals leave the carrot and the roots below it nearly
// level, run out as far as the sides of the sheet, and branch. Above, a tuft
// of feathery fronds, which die back in the winter. It lives two years, and
// flowers in the second.
static void carrot(struct roots *r) {
    struct habit *h = &r->habit;
    h->wander = uniform(r, 0.02f, 0.08f);
    h->kink = 0.5f;
    h->plumb = 0.7f;
    h->droop = 0.99f;
    h->branching = uniform(r, 0.6f, 0.9f);
    h->again = 0.25f;
    h->twig = uniform(r, 0.6f, 0.85f);
    h->spread = uniform(r, 1.35f, 1.5f);
    h->reach = uniform(r, 40, 56);
    h->profile = uniform(r, 0, 0.5f);
    h->taper = uniform(r, 0.25f, 0.4f);
    h->stout = uniform(r, 3, 6.5f);
    h->subsoil = 1;

    const int x = between(r, 28, 44);
    sow(r, x);
    const float length = uniform(r, 0.75f, 1) * room(r);
    const float to = either_side(r);
    ask_fork(r, between(r, 5, 9), 0);
    root(r, x, SEED_Y(r) + 1, 0, length, 0, 1);
    // The other root of the fork is thin from the start. It leaves to one
    // side and soon turns down, and the two go down apart, to much the same
    // depth.
    h->stout = 0;
    h->plumb = 0.75f;
    fork_root(r, 0, to * uniform(r, 1, 1.2f), length * (1 - h->taper) * 0.9f, 0, 2);

    // In its second year the fronds are half as long, and the stalk stands
    // well over them.
    r->less = r->stage.last ? 0.5f : 1;
    const int fronds = between(r, 3, 6);
    const float fan = uniform(r, 0.4f, 0.9f);
    for (int i = 0; i < fronds; i++) {
        float fx = x, fy = r->soil + 1;
        float ang = (i / (float)(fronds - 1) * 2 - 1) * fan + uniform(r, -0.1f, 0.1f);
        const float arch = uniform(r, 0.005f, 0.03f);
        const float bare = uniform(r, 0.3f, 0.5f);
        const int length = between(r, 18, 29);
        // It arches over, but not so far that its branches reach the ground.
        const float most = (1.3f - fabsf(ang)) / length;
        stalk(r, &fx, &fy, &ang, copysignf(arch < most ? arch : most, ang), length, 1, bare,
              6 + i * 9);
    }

    r->less = 1;

    // In its second year it bolts: a stalk from the crown, as tall as there
    // is room for, and on it an umbel, five rays that fan out to a flat top,
    // each with a small head. The seed falls from there.
    const float bolts = later(r);
    float bx = x, by = r->soil + 1, up = uniform(r, -0.1f, 0.1f);
    const int want = between(r, 28, 34), room = r->soil - 8;
    const float tip = stalk(r, &bx, &by, &up, 0, want < room ? want : room, 1, 1, bolts + 4);
    for (int ray = -2; ray <= 2; ray++) {
        const int end_x = nearest(bx) + ray * 4, end_y = nearest(by) - 5 + abs(ray) / 2;
        line(r, tip, tip + 6, nearest(bx), nearest(by), end_x, end_y, 1);
        line(r, tip + 6, tip + 6, end_x - 1, end_y - 1, end_x + 1, end_y - 1, 1);
    }
    r->head_x = nearest(bx);
    r->head_y = nearest(by) - 6;
}

// A potato: the seed tuber, which is there from the start, with a wide, bushy
// mass of roots growing from under it, the outer ones nearly level,
// with laterals that hang from them and branch, and a leafy stem from the top
// of it. From the stem below ground a few short stolons run out sideways, and
// at the end of each a new tuber swells, with an eye or two: a cluster round
// the foot of the stem. The tubers keep clear of each other, and the roots go
// round them.
static void potato(struct roots *r) {
    fibrous(r);
    r->habit.branching = uniform(r, 0.6f, 0.9f);
    r->habit.again = 0.15f;
    r->habit.spread = 1.2f;
    r->habit.droop = 0.85f;
    r->habit.reach = uniform(r, 10, 18);
    r->few = 0;
    r->splay = 0.9f;

    float x = between(r, 30, 38), y = r->soil + 8, ang = 0;
    sown(r, x, y + 3);
    oval(r, x, y + 3, 4, 3, 0);
    lump(r, x, y + 3, 4, 3);
    const int stolons = between(r, 2, 4);
    for (int i = 0; i < stolons; i++) {
        // The tubers are on alternate sides of the stem, each at the end of
        // a short stolon: the first two close under the surface, and the
        // others below and beyond them, all as near the stem as they can be
        // and keep clear of each other.
        const int side = i % 2 ? -1 : 1, rx = between(r, 3, 4) - i / 3, ry = rx - 1;
        const int tuber_y = r->soil + 3 + i / 2 * 4 + between(r, 0, 1);
        const float t = 8 + (r->soil + 8 - tuber_y) * 1.5f + i * 6;
        int tuber_x = nearest(x) + side * (3 + i / 2 * 3);
        while (abs(tuber_x - nearest(x)) < 18 &&
               touching(r, tuber_x + side * rx, tuber_y, rx + 1)) {
            tuber_x += side;
        }
        line(r, t - 4, t, nearest(x), tuber_y, tuber_x, tuber_y, 1);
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
    const float depth = uniform(r, 0.65f, 1) * room(r);
    const float fan = uniform(r, 1.1f, 1.3f);
    crown(r, x, y + 7, between(r, 8, 12), 2, fan, depth, 1);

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

// A bulb in outline, which swells: it widens from a neck at y down and
// narrows again to a rounded bottom, which is closed, with the edges of its
// scales inside it. Its girth when it is full grown is `full`, and it is
// 2 * rows high. One whose time t is 0 is there from the start. One whose
// time is from LATE on comes then by that clock, from the bottom up, a row
// at each 2 of it, and swells sooner. The foot of it, which its roots leave,
// its last three rows, is its full size from the first, and the rest swells
// out over it, and stays so through the winters. Roots are kept out of all
// that the bulb will swell to. Returns the y of its bottom, and notes the
// columns just outside the foot's outline: on the left in each of those
// rows, from the top, and then on the right in each of them, from the
// bottom.
static int bulb(struct roots *r, int x, float y, float full, int rows, int8_t foot[6], float t) {
    r->kept = true;
    const float young = full * (0.6f + 0.4f * grown(r, t, t < LATE ? 70 : 40));
    r->kept = false;
    const float step = t < LATE ? 0 : 2;
    float half = young * 0.3f, was = 0.3f;
    segment(r, t + rows * step, t + rows * step, x - half, y, x + half, y, 1);
    for (int i = 1; i <= rows; i++) {
        const float turn = sine(PI * (0.1f + 0.83f * i / rows));
        const float girth = i < rows - 2 ? young : i > rows - 2 ? full : (young + full) / 2;
        const float next = girth * turn, at = t + (rows - i) * step;
        for (int side = -1; side <= 1; side += 2) {
            if (i < rows) {
                segment(r, at, at, x + side * half, y, x + side * next, y + 2, 1);
            } else {
                // The side of the foot comes in by `in` pixels over its last
                // two rows: by half of that in each, as a run of pixels
                // along the row, so that it is known where the outline is.
                const int from = nearest(x + side * half), base = nearest(y);
                const int in = abs(nearest(x + side * next) - from), mid = in / 2;
                const int upper = mid ? 1 : 0, lower = mid < in ? mid + 1 : in;
                line(r, at, at, from - side * upper, base + 1, from - side * mid, base + 1, 1);
                line(r, at, at, from - side * lower, base + 2, from - side * in, base + 2, 1);
                foot[side < 0 ? 0 : 5] = from + side;
                foot[side < 0 ? 1 : 4] = from - side * upper + side;
                foot[side < 0 ? 2 : 3] = from - side * lower + side;
            }
            segment(r, at, at, x + side * half * 0.45f, y, x + side * next * 0.45f, y + 2, 1);
        }
        const int wide = nearest(full * (was > turn ? was : turn));
        reserve(&(struct box){x - wide, nearest(y), x + wide, nearest(y) + 1});
        was = turn;
        half = next;
        y += 2;
    }
    segment(r, t, t, x - half, y, x + half, y, 1);
    return y;
}

// How much of its width a beard fans to on a side where another bulb is.
#define SHUT 0.7f

// Reserves the box that the roots of a beard draw apart in, as beard()
// says, for one of `count` roots from the foot that runs from `left` to
// `right` with its bottom at y, and says which sides of it are shut. It is
// done there, and before that for a beard that comes after other roots
// which have to keep out of it.
static int lair(struct roots *r, const int8_t *left, const int8_t *right, int y, int count,
                int from, int to) {
    const int margin = count * 2 / 3, x0 = left[0] - margin, x1 = right[5] + margin;
    const int shut = (x0 < from ? 1 : 0) + (x1 > to ? 2 : 0);
    const int sides = y - 2 > r->soil + 1 && shut != 3 ? 3 : 0;
    den(r, x0 < from ? from : x0, sides ? y - 2 : y + 1, x1 > to ? to : x1, y + 1 + margin);
    return shut;
}

// The beard of a bulb, or of a clump of two side by side, whose bottoms are
// both at y: `count` roots that leave from places spread evenly along the
// outside of the foot of the outline, where bulb() noted in foot[] for each
// bulb. Those places are, from left to right: down the last three rows of
// the left-hand side of the first bulb, if they are under the ground; along
// under its bottom; along under the bottom of the second; and up the last
// three rows of the right-hand side of the last. The roots are rays that fan
// out by up to `fan` to either side: the further round a ray leaves, the
// nearer level it sets off, so that each is on its own line. Those at the
// ends are up to `out` long and one in the middle up to `down`. With
// `flare`, the outer ones turn towards level as they go, the outermost by
// that much at each step and the others by much less.
//
// They start closer together than roots can run, and draw apart in a box
// round the foot of the bulb that is reserved for them, which is as much
// bigger as there are more of them, so that they crowd together there; one
// that is not clear of the others where it leaves the box ends there. The
// first, from the middle, goes down at time t0, and then the rest set off one
// every 2 units of time, to the left and to the right by turns, from the
// middle outwards.
//
// The box goes no further left than the column `from`, and no further right
// than `to`, which is where another bulb is or will be. A side on which
// that cuts it short is shut: the roots that fan to that side all leave from
// under the bottom, each as far along it from the middle in proportion;
// every other one of them is left out; and the rest fan SHUT times as wide,
// so that they go down past the other bulb's own. The roots of the other
// side are as they would be with neither side shut.
static void beard(struct roots *r, int bulbs, const int8_t (*foot)[6], int y, int count, float fan,
                  float flare, float down, float out, float t0, int from, int to) {
    const int8_t *left = foot[0], *right = foot[bulbs - 1];
    const int sides = y - 2 > r->soil + 1 ? 3 : 0;
    const int shut = lair(r, left, right, y, count, from, to);
    const int first = left[3] - left[2] - 1;
    const int along = first + (bulbs - 1) * (right[3] - right[2] - 1);
    const float plumb = r->habit.plumb, mid = along * 0.5f;
    for (int i = 0; i < count; i++) {
        const float scale = uniform(r, 0.6f, 1);
        const float lean = uniform(r, -0.06f, 0.06f);
        // Its place among them counted from the outside, left and right by
        // turns, and which of them it is, counted from the left.
        const int place = count - 1 - i;
        const int k = place % 2 ? count - 1 - place / 2 : place / 2;
        const float f = count > 1 ? k / (float)(count - 1) * 2 - 1 : 0;
        // How far along the foot it leaves, in pixels, and where that is.
        const int places = (2 * k + 1) * (along + 2 * sides);
        const bool narrow = f < 0 ? shut & 1 : f > 0 && shut & 2;
        const float across = places / (2.0f * count) - sides - mid;
        const int far =
            narrow ? (int)(mid + across * mid / (mid + sides)) : places / (2 * count) - sides;
        int from_x, from_y = y + 1;
        if (narrow && place / 2 % 2) {
            // It still has the random numbers that it would have had, so
            // that the roots after it are the same with it or without.
            pass_over(r);
            continue;
        }
        if (far < 0) {
            from_x = left[far + sides];
            from_y = y + far + 1;
        } else if (far < first) {
            from_x = left[2] + 1 + far;
        } else if (far < along) {
            from_x = right[2] + 1 + far - first;
        } else {
            from_x = right[3 + far - along];
            from_y = y - (far - along);
        }
        r->habit.plumb = plumb + flare * f * f;
        root(r, from_x, from_y, f * (narrow ? SHUT * fan : fan) + lean,
             (down + (out - down) * fabsf(f)) * scale, 0, i ? t0 + 6 + i * 2 : t0);
    }
    r->habit.plumb = plumb;
}

// An onion: its bulb sits in the surface, its foot just under the ground and
// the rest of it above, under a few long, hollow leaves. From under its
// rounded bottom many long roots fan out, crowding together where they leave
// it, the outer ones nearly level, each straight on the whole but jogging a
// pixel to one side and back as it goes; they do not branch and have hardly a
// twig on them. The leaves die back in the winter and the bulb stays. It
// lives two years, and flowers in the second.
static void onion(struct roots *r) {
    struct habit *h = &r->habit;
    h->wander = uniform(r, 0.005f, 0.015f);
    h->kink = 0.5f;
    h->plumb = uniform(r, 0.997f, 1);
    h->stiff = 1;
    h->twig = 0.15f;
    h->subsoil = uniform(r, 0.4f, 0.8f);

    const int x = between(r, 28, 40), rows = between(r, 6, 7);
    const float full = uniform(r, 7, 9);
    const int neck = r->soil + 4 - 2 * rows;
    const int count = between(r, 13, 16);
    int8_t foot[6];
    const int low = bulb(r, x, neck, full, rows, foot, 0);
    sown(r, x, low - 2);
    const float depth = uniform(r, 0.6f, 0.95f) * (BOTTOM - low);
    const float fan = uniform(r, 1.25f, 1.4f);
    beard(r, 1, &foot, low, count, fan, 0, depth, depth, 1, 0, W);

    const int leaves = between(r, 4, 6);
    const int length = between(r, 24, 32);
    for (int i = 0; i < leaves; i++) {
        const float out = (i - (leaves - 1) * 0.5f) * uniform(r, 0.15f, 0.25f);
        const int size = length - between(r, 0, 6);
        leaf(r, x, neck, out, copysignf(uniform(r, 0.004f, 0.012f), out), size, 1.3f, 0.2f,
             6 + i * 8);
    }

    // In its second year it bolts: a bare stalk from the neck, as tall as
    // there is room for, and on it a round head of flowers, which swells.
    // The seed falls from there.
    const float bolts = later(r);
    float bx = x, by = neck, up = uniform(r, -0.06f, 0.06f);
    const int want = between(r, 30, 38), room = neck - 10;
    const float tip = stalk(r, &bx, &by, &up, 0, want < room ? want : room, 1, 1, bolts + 4);
    const float swell = grown(r, tip, 16);
    const int ball = 1 + (int)(2 * swell + 0.5f);
    if (swell > 0) {
        oval(r, nearest(bx), nearest(by) - ball, ball, ball, tip);
        dot(r, tip, nearest(bx), nearest(by) - ball);
    }
    r->head_x = nearest(bx);
    r->head_y = nearest(by) - 3;
}

// How many roots the beard of each of a snowflake's later bulbs is laid out
// for, of which it lacks one on the side that the first bulb is.
#define OFFSET_ROOTS 6

// A spring snowflake: a bulb buried well down, from round the foot of which a
// wide beard of wavy roots that do not branch spreads, crowding together where
// they leave it, the outer ones turning level as they go, and far longer than
// those in the middle. From the top of the bulb a sheath rises through the
// soil, a tube drawn as two lines, to just above the surface, which it reaches
// before anything else shows. Out of its top come two or three strap leaves,
// and then two or three stalks that arch over, each with a flower nodding at
// its end. Half of them are a clump of two: a second, smaller bulb beside the
// first, its bottom level with it and joined to it by a thread from foot to
// foot, with a sheath of its own, a leaf or two and one flower, which leans
// away from the first, and then the beard is as wide as both.
//
// In its later springs one or two smaller bulbs split off from the first, to
// one side of it and the other, their bottoms level with its own, each on a
// thread from its foot. The first beard is laid so as to leave room for
// them: narrower on a side where one will be, with fewer roots, which go
// down past it. Each has a few roots of its own, a sheath and a leaf, and
// from its second spring another leaf and a flower.
static void snowflake(struct roots *r) {
    struct habit *h = &r->habit;
    h->wander = uniform(r, 0.1f, 0.16f);
    h->kink = 0.7f;
    h->plumb = uniform(r, 0.995f, 1);
    h->stiff = 1;
    h->subsoil = 1;

    const bool clump = chance(r, 0.5f);
    const float full = uniform(r, 5, 7.5f), small = full * uniform(r, 0.65f, 0.8f);
    const int rows = between(r, 6, 8);
    const int count = between(r, 12, 15);
    const int neck = r->soil + between(r, 7, 10), top = r->soil - 2;
    // The first bulb of a clump is left of the middle, and the second to
    // the right of it, clear of it.
    const int x = clump ? between(r, 28, 32) : between(r, 28, 40);
    const int apart = nearest(full + small) + 2, other = x + apart;
    int8_t foot[2][6];
    const int low = bulb(r, x, neck, full, rows, foot[0], 0);
    sown(r, x, low - 3);
    if (clump) {
        // The second is joined to the first by a thread from foot to foot,
        // a row above their bottoms.
        bulb(r, other, neck + 4, small, rows - 2, foot[1], 0);
        line(r, 0, 0, foot[0][4], low - 1, foot[1][1], low - 1, 1);
    }

    // The bulbs that split off later, which have random numbers of their
    // own, so that the rest of the plant is the same whatever they are. A
    // plant of one bulb gets one in its second spring, to one side, and
    // half of them another in the third, to the other side; a clump gets
    // one, to the left of its first bulb, in either. Each is smaller than
    // the others, with its bottom level with theirs, and comes from the
    // foot of the first bulb at the end of a thread. Its place is kept for
    // it from the start, with the way up for its sheath, and the box that
    // its own roots leave in.
    const uint32_t shoot = r->rng;
    r->rng = mix(shoot);
    const int more = clump || chance(r, 0.5f) ? 1 : 2, lone = between(r, 1, 2);
    const int way = clump ? -1 : either_side(r), deep = low - 2 * (rows - 2);
    int8_t late[2][6], at[2];
    int from = 0, to = W;
    for (int k = 0; k < more; k++) {
        const int side = k ? -way : way, near = side < 0 ? 4 : 1;
        const float tiny = full * uniform(r, 0.55f, 0.68f);
        const float born = LATE + 1 + (clump ? lone - 1 : k) * (GROWS_ON / 2);
        at[k] = x + side * (nearest(full + tiny) + 2);
        bulb(r, at[k], deep, tiny, rows - 2, late[k], born + 4);
        line(r, born, born + 4, foot[0][5 - near], low - 1, late[k][near], low - 1, 1);
        reserve(&(struct box){at[k] - 1, r->soil + 1, at[k] + 1, deep});
        reserve(&(struct box){side < 0 ? at[k] : x, deep, side < 0 ? x : at[k], low});
        // Its roots' box stops under the near side of its foot, and the
        // first bulb's two pixels short of that.
        if (side < 0) {
            from = late[k][3] + 2;
            lair(r, late[k], late[k], low, OFFSET_ROOTS, 0, late[k][3]);
        } else {
            to = late[k][2] - 2;
            lair(r, late[k], late[k], low, OFFSET_ROOTS, late[k][2], W);
        }
    }
    r->rng = shoot;

    const float depth = uniform(r, 0.4f, 0.7f) * (BOTTOM - low);
    const float fan = uniform(r, 1.05f, 1.2f);
    beard(r, clump ? 2 : 1, foot, low, clump ? count + 6 : count, fan, 0.04f, depth, 50, 1, from,
          clump ? W : to);

    const float up = 2 + (neck - top) * 1.5f;
    for (int side = -1; side <= 1; side += 2) {
        line(r, 2, up, x + side, neck, x + side, top, 1);
        if (clump) {
            line(r, 2, up + 6, other + side, neck + 4, other + side, top, 1);
        }
    }
    reserve(&(struct box){x - 1, r->soil + 1, x + 1, neck});
    if (clump) {
        // The second sheath, and what is between the two bulbs.
        reserve(&(struct box){other - 1, r->soil + 1, other + 1, neck + 4});
        reserve(&(struct box){x, neck, other, low});
    }

    const int leaves = between(r, 2, 3);
    const int length = between(r, 20, 26);
    const float width = uniform(r, 1.6f, 2.3f);
    for (int i = 0; i < leaves; i++) {
        const float out = (i - (leaves - 1) * 0.5f) * uniform(r, 0.35f, 0.55f);
        const int size = length - between(r, 0, 5);
        leaf(r, x, top, out, copysignf(uniform(r, 0.005f, 0.02f), out), size, width, 0.2f,
             up + i * 8);
    }
    for (int i = between(r, 2, 3); i > 0; i--) {
        float bx = x, by = top, lean = (i % 2 ? 1 : -1) * uniform(r, 0.05f, 0.25f);
        const float arch = copysignf(uniform(r, 0.035f, 0.05f), lean);
        const int rise = between(r, 18, 24);
        const float t = stalk(r, &bx, &by, &lean, arch, rise, 1, 1, up + 18 + i * 12);
        leaf(r, bx, by, copysignf(2.8f, arch), 0, 5, 2, 0.4f, t);
    }
    if (clump) {
        // The second bulb's shoot: smaller, and later.
        const float out = uniform(r, 0.3f, 0.5f), bend = uniform(r, 0.005f, 0.02f);
        leaf(r, other, top, out, bend, length - between(r, 6, 9), width, 0.2f, up + 14);
        float bx = other, by = top, lean = uniform(r, 0.05f, 0.2f);
        const float arch = uniform(r, 0.04f, 0.05f);
        const float t = stalk(r, &bx, &by, &lean, arch, between(r, 14, 18), 1, 1, up + 40);
        leaf(r, bx, by, 2.8f, 0, 5, 2, 0.4f, t);
    }

    // Each later bulb has a few roots of its own, which fan away from the
    // first bulb, and a sheath. In the spring that it comes its shoot is
    // late and is one leaf; in a spring after that it comes with the rest,
    // with a second leaf and a flower on a short stalk, which arches away
    // from the others if there is room for it to.
    for (int k = 0; k < more; k++) {
        const int side = k ? -way : way, year = 1 + (clump ? lone - 1 : k);
        const float born = LATE + 1 + (year - 1) * (GROWS_ON / 2);
        const float down = uniform(r, 9, 13);
        beard(r, 1, &late[k], low, OFFSET_ROOTS, 0.75f * fan, 0.02f, down, 1.7f * down, born + 12,
              side < 0 ? 0 : late[k][2], side < 0 ? late[k][3] : W);
        const int now = r->stage.year;
        const float t = now < year ? 1e9f : now == year ? 0.4f * r->full : 2;
        const float rise = t + (deep - top) * 1.5f;
        for (int edge = -1; edge <= 1; edge += 2) {
            line(r, t, rise, at[k] + edge, deep, at[k] + edge, top, 1);
        }
        const float out = side * uniform(r, 0.1f, 0.3f);
        const float bend = side * uniform(r, 0.005f, 0.015f);
        const int size = length - between(r, 8, 11);
        // The leaf of its first spring always comes, and as it is rolled.
        const uint32_t vary = r->vary;
        r->vary = now == year ? 0 : vary;
        leaf(r, at[k], top, out, bend, size, width, 0.2f, rise);
        r->vary = vary;
        const float in = -side * uniform(r, 0, 0.15f);
        const int less = between(r, 2, 5);
        const bool room = side < 0 ? at[k] > LEFT + 9 : at[k] < RIGHT - 9;
        float bx = at[k], by = top, lean = side * uniform(r, 0.05f, 0.15f);
        const float arch = (room ? side : -side) * uniform(r, 0.04f, 0.05f);
        const int tall = between(r, 11, 14);
        const float then = now > year ? rise : 1e9f;
        leaf(r, at[k], top, in, -bend, size - less, width, 0.2f, then + 8);
        if (!room) {
            lean = -lean;
        }
        const float open = stalk(r, &bx, &by, &lean, arch, tall, 1, 1, then + 20);
        leaf(r, bx, by, copysignf(2.8f, arch), 0, 5, 2, 0.4f, open);
    }
}

// Grasses.

// Ryegrass: a dense fan of fine roots from under the crown, the outer
// ones running out almost level and the inner ones hanging as a curtain,
// which long laterals that soon turn down hang in too, under a tuft of
// blades and maybe a stalk in flower.
static void ryegrass(struct roots *r) {
    fibrous(r);
    r->habit.branching = uniform(r, 0.6f, 0.9f);
    r->habit.spread = uniform(r, 1.1f, 1.3f);
    r->habit.droop = 0.75f;
    r->habit.reach = uniform(r, 14, 24);
    r->habit.subsoil = 1;
    r->few = 0.1f;
    r->past = 1.3f;
    r->splay = 0.8f;

    // Near the middle of the sheet, so that the fan has room on both sides.
    const int x = between(r, 34, 38);
    sow(r, x);
    const float depth = uniform(r, 0.7f, 1) * room(r);
    const float fan = uniform(r, 1.2f, 1.4f);
    crown(r, x, SEED_Y(r) + 2, between(r, 16, 20), 4, fan, depth, 1);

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
    // The clump is bigger every year: two more blades for each, to either
    // side, further out than the others.
    const uint32_t first = r->rng;
    for (int more = 0; more < 2 * r->stage.year; more++) {
        const float out = open + 0.15f + 0.1f * (more / 2) + uniform(r, -0.1f, 0.1f);
        const float bend = uniform(r, 0.005f, 0.035f);
        const int rise = tall + between(r, -4, 2);
        float bx = x, by = r->soil + 1, ang = more % 2 ? -out : out;
        stalk(r, &bx, &by, &ang, copysignf(bend, ang), rise, 1, 1, 8 + more * 5);
    }
    // Its roots grow on as they were rolled for in its first year, when it
    // had no more of these: so they keep their course from year to year.
    r->rng = first;
    grow_on(r, x, 18);
}

// One step of a creeping rhizome: from (*x, *y), three pixels on at *ang,
// which is measured like a root's and turns back towards the depth `bed`
// that the rhizome keeps to, which makes it wave. Its course has random
// numbers of its own, in *course, since it is gone over twice.
static void creep(struct roots *r, uint32_t *course, float dir, float bed, float *x, float *y,
                  float *ang) {
    const uint32_t mine = r->rng;
    r->rng = *course;
    *ang += (dir * (1.55f + (*y - bed) * 0.06f) - *ang) * 0.5f + uniform(r, -0.2f, 0.2f);
    *course = r->rng;
    r->rng = mine;
    const float down = *y + 3 * cosine(*ang);
    *x += 3 * sine(*ang);
    *y = down > r->soil + 3 ? down : r->soil + 3;
}

// Couch grass: a thin, gently waving rhizome running right under the surface
// from the seed towards the far side of the sheet. At evenly spaced nodes
// roots hang down from it and a small tiller of blades comes up; the younger
// ones are smaller. Under the first, which is the main
// plant, the roots are a deep curtain; under the others, a small tuft. The
// tip of the rhizome turns up, and in later years the rhizome creeps on from
// there.
static void couch(struct roots *r) {
    struct habit *h = &r->habit;
    h->wander = uniform(r, 0.03f, 0.08f);
    h->kink = 0.5f;
    h->twig = uniform(r, 0.6f, 0.85f);
    h->plumb = 0.75f;
    h->subsoil = 1;

    const float dir = either_side(r);
    const int start = between(r, 6, 9);
    float x = dir > 0 ? LEFT + start : RIGHT - start, y = SEED_Y(r) + 1;
    sow(r, x);

    const int steps = between(r, 11, 14);
    const int gap = between(r, 4, 5);
    const float bed = r->soil + uniform(r, 3, 4.5f);
    const float fan = gap * uniform(r, 0.13f, 0.16f);
    const float depth = uniform(r, 0.7f, 0.95f) * room(r);
    const int tall = between(r, 6, 12);
    // What the roots under each node of the rhizome draw apart in is all
    // reserved before any roots, so that the roots of one node keep clear of
    // the others.
    const uint32_t course = next(r);
    uint32_t first = course, again = course;
    float ang = dir * 0.8f, node_x = x, node_y = y;
    for (int i = 0; i <= steps; i++) {
        if (i % gap == 0) {
            reserve(&(struct box){nearest(node_x) - 4, nearest(node_y) + 1, nearest(node_x) + 4,
                                  nearest(node_y) + 5});
        }
        creep(r, &first, dir, bed, &node_x, &node_y, &ang);
    }
    ang = dir * 0.8f;
    for (int i = 0; i <= steps; i++) {
        const float t = 1 + i * 4;
        const float age = 1 - 0.5f * i / steps;
        if (i % gap == 0) {
            const int most = between(r, 3, 4);
            crown(r, nearest(x), nearest(y) + 1, i ? most : most + 5, 2, fan,
                  i ? depth * age * 0.45f : depth, t + 2);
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
        const float from_x = x, from_y = y;
        creep(r, &again, dir, bed, &x, &y, &ang);
        segment(r, t, t + 4, from_x, from_y, x, y, 1);
    }
    // The tip is a stalk, whose angle is measured from straight up.
    const float end_x = x, end_y = y;
    float up = dir * 1.4f;
    stalk(r, &x, &y, &up, -dir * 0.2f, 4, 1, 1, 1 + steps * 4);

    // In the two springs after its first the rhizome creeps on from there,
    // as far again as two more nodes, or to the side of the sheet. Each new
    // node roots when the rhizome gets to it, and a tiller comes up from it,
    // as far on in its growth as the rest of the shoot is then, as it does
    // again every year after.
    x = end_x;
    y = end_y;
    const int more = 2 * gap;
    for (int j = 1; j <= more; j++) {
        const float step = (GROWS_ON - 1.0f) / more, reaches = LATE + 1 + step * j;
        const float from_x = x, from_y = y;
        creep(r, &again, dir, bed, &x, &y, &ang);
        if (x < EDGE_LEFT || x > EDGE_RIGHT) {
            // It is cut off where it leaves the sheet, as a root is.
            break;
        }
        segment(r, reaches - step, reaches, from_x, from_y, x, y, 1);
        if (j % gap || x < LEFT + 3 || x > RIGHT - 3) {
            continue;
        }
        const float springs = j * 2.0f / more - 0.001f;
        const float shoots = due(r, reaches) ? 3 + (springs - (int)springs) * (r->full - 3) : 1e9f;
        const int most = between(r, 3, 4);
        crown(r, nearest(x), nearest(y) + 1, most, 2, fan, depth * 0.4f, reaches + 1);
        float tx = x, ty = y, lean = uniform(r, -0.1f, 0.1f);
        const float parts = stalk(r, &tx, &ty, &lean, 0, (int)(y - r->soil), 1, 1, shoots);
        for (int blade = 0; blade < 2; blade++) {
            float bx = tx, by = ty, out = lean + (blade - 0.5f) * 0.8f + uniform(r, -0.15f, 0.15f);
            const int rise = tall / 2 + between(r, -1, 2);
            stalk(r, &bx, &by, &out, copysignf(uniform(r, 0.005f, 0.03f), out), rise, 1, 1, parts);
        }
    }
}

// Maize: a tall stalk in joints, with a long leaf from each joint but the
// lowest, which rises, arches over and hangs down, the tips of some of them
// split into strands, and a tassel on top. From under the seed a wide, shallow
// fan of nearly straight roots spreads, which fork, the outer ones nearly
// level, and a short brace root comes down to the soil from each side of the
// lowest joint. The soil is low on the sheet to leave room.
static void maize(struct roots *r) {
    fibrous(r);
    r->habit.wander = uniform(r, 0.02f, 0.05f);
    r->habit.kink = 0.25f;
    r->habit.plumb = uniform(r, 0.94f, 0.98f);
    r->habit.droop = 0.97f;
    r->habit.branching = 0.6f;
    r->habit.spread = 1.1f;
    r->habit.reach = 18;
    r->splay = 0.9f;

    float x = between(r, 30, 38), y = r->soil + 1, ang = uniform(r, -0.03f, 0.03f);
    sow(r, x);
    const float depth = uniform(r, 0.45f, 0.7f) * room(r);
    const float fan = uniform(r, 1.3f, 1.45f);
    crown(r, x, SEED_Y(r) + 2, between(r, 12, 16), 4, fan, depth, 1);

    const int joints = between(r, 6, 7);
    float t = 6;
    for (int i = 0; i < joints; i++) {
        t = joint(r, &x, &y, ang, i < 2 ? 5 : between(r, 6, 7), i < 3 ? 3 : 2, t);
        ang += uniform(r, -0.04f, 0.04f);
        const float side = i % 2 ? -1 : 1;
        if (i == 0) {
            for (int both = -1; both <= 1; both += 2) {
                const float reach = uniform(r, 13, 17);
                den(r, nearest(x) - 1, nearest(y) - 1, nearest(x) + 1, nearest(y) + 1);
                root(r, x + both, y, both * uniform(r, 1, 1.2f), reach, 1, t);
            }
        } else {
            // A leaf: it rises from the joint, arches over and hangs down.
            // The tips of some of them split with age, into two or three
            // short strands.
            float lx = x, ly = y, out = ang + side * uniform(r, 0.5f, 0.7f);
            const int rise = between(r, 6, 9), arch = between(r, 8, 10), hang = between(r, 2, 5);
            const float droop = uniform(r, 2.5f, 2.9f);
            const int strands = chance(r, 0.6f) ? between(r, 1, 2) : 0;
            const float fray = uniform(r, 20, 50);
            float done = stalk(r, &lx, &ly, &out, side * 0.02f, rise, 1, 1, t);
            done = stalk(r, &lx, &ly, &out, (side * droop - out) / arch, arch, 1, 1, done);
            done = stalk(r, &lx, &ly, &out, 0, hang, 1, 1, done);
            const float split_x = lx, split_y = ly;
            done = stalk(r, &lx, &ly, &out, 0, 4, 1, 1, done);
            for (int k = 0; k < strands; k++) {
                const float to = out + (k ? -0.6f : 0.6f);
                segment(r, done + fray, done + fray + 6, split_x, split_y,
                        split_x + 4.5f * sine(to), split_y - 4.5f * cosine(to), 1);
            }
        }
    }
    stalk(r, &x, &y, &ang, 0, 6, 1, 0.1f, t);
}

// Low and odd plants.

// Ribwort plantain: a rosette of long, narrow leaves, and two or three
// flower spikes on long bare stalks. Its roots go deep and spread wide: a
// tuft from under the crown, wiry and much kinked, with laterals that
// hang and branch, and make a mesh.
static void ribwort(struct roots *r) {
    struct habit *h = &r->habit;
    h->wander = uniform(r, 0.08f, 0.16f);
    h->kink = 0.8f;
    h->plumb = uniform(r, 0.88f, 0.94f);
    h->droop = 0.85f;
    h->branching = uniform(r, 0.6f, 0.9f);
    h->again = 0.15f;
    h->twig = uniform(r, 0.6f, 0.85f);
    h->spread = uniform(r, 1.1f, 1.4f);
    h->reach = uniform(r, 12, 20);
    h->profile = uniform(r, 0, 0.5f);
    h->subsoil = 1;
    r->splay = 0.5f;

    float x = between(r, 30, 38), y = r->soil + 1, ang = 0;
    sow(r, x);
    const int count = between(r, 10, 12);
    const float depth = uniform(r, 0.7f, 1) * room(r);
    const float fan = uniform(r, 1, 1.3f);
    crown(r, x, SEED_Y(r) + 2, count, 3, fan, depth, 1);

    // Where it stands, for the roots that grow on, which are not to shift
    // as its stem does.
    const float stands = upright(r, x, 4);
    const float t = stalk(r, &x, &y, &ang, 0, 4, 2, 1, 6);
    const int leaves = between(r, 4, 6);
    const int length = between(r, 16, 22);
    const float width = uniform(r, 1.6f, 2.4f);
    const float tip = uniform(r, 0.3f, 1);
    const float lift = uniform(r, 0.008f, 0.02f);
    // On alternate sides, from the lowest and longest leaves to the shortest,
    // so the youngest leaves come last.
    for (int i = 0; i < leaves; i++) {
        const int side = i % 2 ? -1 : 1, rank = i / 2;
        const float out = 1.3f - 0.3f * rank + uniform(r, -0.08f, 0.08f);
        leaf(r, x, y, side * out, -side * lift, (int)((length - 7 * rank) * uniform(r, 0.75f, 1)),
             width, tip, t + i * 6);
    }
    // The spikes: a stalk, and a head on it that thickens.
    for (int i = between(r, 2, 3); i > 0; i--) {
        float sx = x, sy = y, up = (i - 2) * uniform(r, 0.12f, 0.25f);
        const int rise = between(r, 16, 24);
        const float top = stalk(r, &sx, &sy, &up, 0, rise, 1, 1, t + 20 + i * 10);
        joint(r, &sx, &sy, up, between(r, 4, 5), 2, top);
    }
    // The rosette is bigger every year: two more leaves for each, to either
    // side, under the others.
    const uint32_t first = r->rng;
    for (int more = 0; more < 2 * r->stage.year; more++) {
        const float out = 1.45f - 0.12f * (more / 2) + uniform(r, -0.08f, 0.08f);
        leaf(r, x, y, more % 2 ? -out : out, more % 2 ? lift : -lift, length - 2 - 3 * (more / 2),
             width, tip, t + 4 + more * 6);
    }
    // Its roots grow on as they were rolled for in its first year, when it
    // had no more of these: so they keep their course from year to year.
    r->rng = first;
    grow_on(r, stands, 18);
}

// A frond of a fern, whose foot comes straight up from (x, y) to the surface.
// From there it goes at angle ang (0 is straight up), arching by bend at each
// pixel. It comes up coiled from time t0 and unrolls from the surface,
// lengthening as it does, until `most` of it is open: 1 for all of it.
// If not all of it opens, it keeps a coil: a fiddlehead.
// The open part has side branches in pairs, longer as they age, up to
// r->pinna near its foot and shorter towards its tip; the rest is a spiral at
// its end, which winds tighter towards its middle. It sags as a stem does.
static void frond(struct roots *r, float x, float y, float ang, float bend, int length, float most,
                  float t0) {
    // It differs from year to year in its lean, its arch and its length.
    const int rolled = length;
    ang += varied(r, 0.15f);
    bend *= 1 + varied(r, 0.3f);
    length -= (int)(length * fabsf(varied(r, 0.15f)));
    const float span = length * 3;
    const float age = !due(r, t0) ? 0 : due(r, t0 + span) ? 1 : (when(r) - t0) / span;
    // The coil is a part of what has yet to open, less while it is coming up.
    const int open = length * most * age;
    const int whole = open + (length - open) * 0.55f * (age * 8 < 1 ? age * 8 : 1);
    float ux = sine(ang), uy = -cosine(ang);
    const float sags = sagging(r, ang, 0.35f);
    grown(r, t0 + span, 14);
    segment(r, t0, t0, x, y, x, r->soil - 1, 1);
    y = r->soil - 1;
    for (int i = 0; i < rolled; i++) {
        float by = bend + uniform(r, -0.03f, 0.03f);
        if (i >= whole || !due(r, t0)) {
            continue;
        }
        if (i >= open) {
            // The spiral: a pixel's turn is as sharp as its circle is small.
            const float radius = 0.7f + (1 + (whole - open) * 0.16f) * (whole - i) / (whole - open);
            by = copysignf(radius > 1.1f ? 1 / radius : 0.9f, bend);
        }
        by += sag(r, y, ang + by, sags);
        ang += by;
        turn(&ux, &uy, by);
        const float nx = within(r, x + ux), ny = rest(r, y, y + uy);
        segment(r, t0, t0, x, y, nx, ny, 1);
        x = nx;
        y = ny;
        if (i < open && i % 3 == 0 && i * 5 > length) {
            // The branches leave at 1.1 radians to either side.
            const float opened = t0 + span * (i + 1) / (length * most);
            const float branch = r->pinna * (1.1f - i / (float)length) * grown(r, opened, 14);
            for (int side = -1; side <= 1 && branch >= 1; side += 2) {
                segment(r, t0, t0, x, y, x + branch * (0.454f * ux - side * 0.891f * uy),
                        y + branch * (0.454f * uy + side * 0.891f * ux), 1);
            }
            // A frond that has opened sheds spores from along it, which
            // drift off as dust.
            if (i % 6 == 0) {
                adrift(r, t0 + span, nearest(x), nearest(y), 1 + (i * 5 + rolled) % 14, i,
                       DUST_PUFF);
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
    r->kept = true;
    const int thick = 1 + (int)(2 * grown(r, 1, THICKEN) + 0.5f);
    r->kept = false;
    sow(r, x);
    line(r, 1, 1 + length * 0.5f, x, y, x + dir * length, y, thick);
    for (int knob = 2; knob < length && thick == 3; knob += 3) {
        dot(r, 1 + knob * 0.5f, x + dir * knob, y + (knob % 2 ? 2 : -2));
    }
    const float depth = uniform(r, 0.55f, 0.9f) * room(r);
    const float fan = uniform(r, 0.3f, 0.7f);
    const int middle = x + dir * length / 2;
    den(r, middle - length / 2, y - 1, middle + length / 2, y + 1);
    tuft(r, middle, y + 1, between(r, 5, 8), length / 2, false, fan, depth, 2 + length * 0.5f);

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
    // It has more fronds every year: one more for each, shorter ones, which
    // come up between the others.
    const uint32_t first = r->rng;
    for (int more = 0; more < r->stage.year; more++) {
        const float out = dir * (0.15f + 0.3f * more) + uniform(r, -0.1f, 0.1f);
        const float arch = uniform(r, 0.01f, 0.025f);
        const int tall = between(r, 16, 22);
        frond(r, x + dir * length * (more + 1.0f) / fronds, y - 1, out, copysignf(arch, out), tall,
              1, 16 + more * 12);
    }
    // Its roots grow on as they were rolled for in its first year, when it
    // had no more of these: so they keep their course from year to year.
    r->rng = first;
    grow_on(r, middle, 18);
}

// A cactus: above ground, a fat column in outline with a domed top, ribs and
// spines, which is what sets it apart. It starts as a small dome and rises,
// filling out as it goes. Its foot is buried: the outline goes on a little way
// below the surface and closes there, round the seed. Its roots are shallow
// and wide, and there are few of them. One short taproot goes straight down
// from the bottom of the foot, first. Then three to five roots to either side
// run out under the surface, wavering, towards the edges of the sheet and off
// them: one from the side of the foot, which stays nearly level; one from a
// bottom corner of it, which sets off steeper and turns level; and the rest
// from the top of the taproot, one below another and to either side by turns,
// each a little steeper than the one above it, so that they keep apart. One of
// those is left out if the taproot bends to its side where it would leave. All
// of them are bare until late in the plant's growth, when short sprays of fine
// roots come out along them, from the foot outwards.
static void cactus(struct roots *r) {
    struct habit *h = &r->habit;
    h->wander = uniform(r, 0.03f, 0.06f);
    h->plumb = 0.8f;
    h->stiff = 1;
    h->kink = 0.5f;
    h->twig = uniform(r, 0.3f, 0.45f);
    h->late = 0.65f;
    h->taper = 0.6f;
    h->subsoil = 1;

    const int x = between(r, 30, 38);
    const float full_girth = uniform(r, 5, 9);
    const int foot = full_girth < 7 ? 3 : 4, deep = r->soil + 5;
    sow(r, x);
    den(r, x - foot, r->soil + 1, x + foot, deep);
    const int count = between(r, 6, 10), more = either_side(r);
    const float tap = uniform(r, 0.5f, 1) * room(r) / 3;
    const float tilt = uniform(r, -0.03f, 0.03f);
    const float wander = h->wander;
    const int first = between(r, 6, 8);
    // As far as from the foot to an edge of the sheet, and a good deal more
    // for their wavering.
    const float left = (x - foot - EDGE_LEFT) * 1.5f + 6;
    const float right = (EDGE_RIGHT - x - foot) * 1.5f + 6;
    // The third and any more on a side fork from the taproot, which is
    // nearly straight, so that they can leave it to either side, and grows
    // fast enough for them to be full grown in time.
    for (int i = 4; i < count; i++) {
        ask_fork(r, first + (i - 4) * 2, i - 4);
    }
    h->reach = left > right ? left : right;
    h->wander = 0.02f;
    h->kink = 0;
    root(r, x, deep, tilt, tap, 0, 6);
    h->reach = 0;
    h->wander = wander;
    h->kink = 0.5f;
    for (int i = 0; i < count; i++) {
        const float lean = uniform(r, -0.02f, 0.02f);
        // Which side it is on, and which of those on that side it is, from
        // the top: the lower it leaves, the steeper it sets off. All but
        // the top one turn towards level as they go.
        const int side = i % 2 ? -more : more, tier = i / 2;
        const float far = side < 0 ? left : right;
        const float out = side * (tier > 1 ? 1.24f - 0.04f * tier + lean
                                  : tier   ? 1.0f + lean
                                           : 1.45f + lean);
        h->plumb = tier > 1 ? 1.02f : tier ? 1.035f : 1;
        if (tier > 1 && fork_clear(r, i - 4, side)) {
            fork_root(r, i - 4, out, far, 0, 4);
        } else if (tier == 1) {
            root(r, x + side * (foot - 1), deep, out, far, 0, 12 + 4 * i);
        } else if (tier == 0) {
            root(r, x + side * foot, r->soil + 3, out, far, 0, 12 + 4 * i);
        }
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
    // Through the middle of its long stand it flowers: a flower on its top,
    // three petals that lengthen and then five, which stands open and then
    // closes the same way.
    const float summer = r->stage.summer, open = summer < 0.5f ? 5 * summer - 1 : 4 - 5 * summer;
    const float size = open <= 0 ? 0 : open < 1 ? 1 + 3 * open : 4;
    // It is shut for the first fifth of the stand, and the last.
    if (open > 0) {
        r->astir = true;
    } else {
        holds(r, 0.2f);
    }
    for (int petal = -2; petal <= 2 && size > 0; petal++) {
        if (abs(petal) < 2 || open >= 0.6f) {
            segment(r, 6, 6, x, y, x + size * sine(petal * 0.75f), y - size * cosine(petal * 0.75f),
                    1);
        }
    }
}

// Water plants.

// Water over the soil, which is there from the start: `deep`, unless its
// depth is settled already, as it is for all of a line of plants by the
// first of them. Its surface is the line that the sheet's rulers start from,
// and there are a few dashes in it. The mud under it has no line, only a dot
// at every fourth pixel, which whatever lies on it covers. Returns the y of
// the surface.
static int water(struct roots *r, int deep) {
    r->pond = r->pond ? r->pond : deep;
    r->water = r->soil - r->pond;
    r->plain = r->kept = true;
    for (int x = AXIS_X + 3; x < W; x += 4) {
        dot(r, 0, x, r->soil);
    }
    for (int i = between(r, 3, 5); i > 0; i--) {
        const int x = between(r, LEFT, RIGHT - 4), y = between(r, r->water + 6, r->soil - 8);
        line(r, 0, 0, x, y, x + 3, y, 1);
    }
    r->plain = r->kept = false;
    return r->water;
}

// A water lily, for which the sheet is a pond, with mud under the water. In
// the mud, a long rhizome that thickens, with wavy roots fanning out under
// it, on which there are few twigs. From one end of the rhizome a bundle of
// long stalks rises through the water, one after another, and when one
// reaches the surface a pad with a slit in it spreads out there: three to
// five pads of mixed sizes, side by side, and maybe a flower, which opens on
// a stalk of its own, and maybe a last stalk that has not got to the surface
// yet.
static void water_lily(struct roots *r) {
    fibrous(r);
    r->habit.wander *= 1.6f;
    r->habit.twig *= 0.4f;
    r->splay = 0.8f;

    const int surface = water(r, between(r, 28, 36));

    const float dir = either_side(r);
    const int start = between(r, 12, 18), length = between(r, 18, 28);
    const int x = dir > 0 ? start : W - start, y = SEED_Y(r) + 1;
    sow(r, x);
    r->kept = true;
    line(r, 1, 1 + length * 0.5f, x, y, x + dir * length, y,
         1 + (int)(2 * grown(r, 1, THICKEN) + 0.5f));
    r->kept = false;
    const float depth = uniform(r, 0.55f, 0.95f) * room(r);
    const float fan = uniform(r, 0.6f, 1);
    const int middle = x + dir * length / 2;
    den(r, middle - length / 2, y - 1, middle + length / 2, y + 1);
    tuft(r, middle, y + 1, between(r, 8, 12), length / 2, false, fan, depth, 2 + length * 0.5f);

    // Three to five pads, of mixed sizes; on six plants in ten a flower as
    // well; and on half of them one more stalk, which is still on its way
    // up when the plant is full grown. They rise in that order, one after
    // another, each to its own place on the surface: the places are side
    // by side from the rhizome's end of the sheet, two clear columns apart,
    // each as wide as what will lie there, and the widest pads give way
    // until all of them fit.
    const int pads = between(r, 3, 5);
    const bool flower = chance(r, 0.6f), rising = chance(r, 0.5f);
    const int stalks = pads + flower + rising;
    int8_t half[11], to[11];
    int wide = 0;
    for (int i = 0; i < stalks; i++) {
        half[i] = i < pads ? between(r, 3, 6) : flower && i == pads ? 7 : 1;
        wide += 2 * half[i] + 3;
    }
    while (wide > 60) {
        int widest = 0;
        for (int i = 1; i < pads; i++) {
            widest = half[i] > half[widest] ? i : widest;
        }
        half[widest]--;
        wide -= 2;
    }
    for (int place = 0, at = 7 + between(r, 0, 60 - wide); place < stalks; place++) {
        const int i = dir > 0 ? place : stalks - 1 - place;
        to[i] = at + half[i];
        at += 2 * half[i] + 3;
    }
    // In each later year two more pads come up, one to either side of those
    // that there are, as far from them as they are from each other; one
    // that has no room left on the sheet does not come.
    int left = W, right = 0;
    for (int i = 0; i < stalks; i++) {
        left = to[i] - half[i] < left ? to[i] - half[i] : left;
        right = to[i] + half[i] > right ? to[i] + half[i] : right;
    }
    for (int more = 0; more < 4; more++) {
        const int size = 3 + (more + pads) % 3;
        half[stalks + more] = size;
        to[stalks + more] = more % 2 ? left - 3 - size : right + 3 + size;
        left -= more % 2 ? 2 * size + 3 : 0;
        right += more % 2 ? 0 : 2 * size + 3;
    }
    for (int i = 0; i < stalks + 4; i++) {
        // Each stalk sways on its way up from the rhizome to its place. The
        // one that is still rising has got only part of the way.
        const bool short_of = rising && i == stalks - 1;
        const float from = x + dir * (1 + 1.5f * i);
        const float sway = uniform(r, -3, 3), part = uniform(r, 0.45f, 0.75f);
        if (i >= stalks &&
            (r->stage.year <= (i - stalks) / 2 || to[i] - half[i] < 1 || to[i] + half[i] > W - 2)) {
            continue;
        }
        const int steps = (y - surface) / 3, climbed = short_of ? (int)(steps * part) : steps;
        float sx = from, sy = y - 1, t = 8 + i * 10;
        for (int j = 1; j <= climbed; j++) {
            const float u = j / (float)steps;
            // It bows one way below the middle of its rise, the other above.
            const float bow = sway * 10.4f * u * (1 - u) * (1 - 2 * u);
            const float nx = from + (to[i] - from) * u * u * (3 - 2 * u) + bow;
            const float ny = y - 1 + (surface - y + 1) * u;
            segment(r, t, t + 4.5f, sx, sy, nx, ny, 1);
            t += 4.5f;
            sx = nx;
            sy = ny;
        }
        if (short_of) {
            // Its leaf is still rolled up at its tip.
            segment(r, t, t, sx, sy - 1, sx, sy, 2);
        } else if (flower && i == pads) {
            for (int petal = -1; petal <= 1; petal++) {
                leaf(r, to[i], surface - 1, petal * 0.8f, 0, petal ? 7 : 8, 1.8f, 0, t);
            }
        } else {
            // The pad lies on the water, however big it has got.
            const float spread = grown(r, t, 30);
            const float size = spread * (1 - fabsf(varied(r, 0.3f)));
            const int rx = 1 + (int)((half[i] - 1) * size + 0.5f), ry = rx > 2 ? 2 : 1;
            if (spread > 0) {
                oval(r, to[i], surface - ry, rx, ry, t);
                line(r, t, t, to[i], surface - ry, to[i], surface - 1, 1);
            }
        }
    }

    // In the springs after its first the rhizome creeps on from its far
    // end, as far as the sheet has room for, and roots along the new part.
    const int end = x + dir * length;
    const int room = (dir > 0 ? EDGE_RIGHT - end : end - EDGE_LEFT) - 3;
    const int on = room < 16 ? room : 16;
    const int roots = between(r, 4, 6);
    grow_on(r, middle, 16);
    if (on > 4) {
        line(r, LATE + 1, LATE + 45, end, y, end + dir * on, y, 2);
    }
    for (int k = 0; k < roots && on > 4; k++) {
        // A root from under the new part, where there is room for it among
        // those that are there already.
        const int from = end + (dir > 0 ? 1 : 1 - on) + k * (on - 2) / (roots - 1);
        const float span = depth * 0.7f * uniform(r, 0.6f, 1), lean = uniform(r, -0.3f, 0.3f);
        r->start = (struct box){from - 1, y + 1, from + 1, y + 3};
        r->solid = false;
        r->beside[0] = r->beside[2] = 0;
        if (!rootless(r)) {
            launch(r, from, y + 2, lean, span, 0, LATE + 50 + k * 3);
        }
    }
}

// A mangrove, standing in water over mud, whose surface is dotted in: a thin
// stem from the mud carries a short, thick trunk above the water, with a
// small crown of leaves on a few twigs. Stilt roots arch out from the foot of
// the trunk, the higher ones further, and down through the water and deep
// into the mud, where they branch.
static void mangrove(struct roots *r) {
    fibrous(r);
    r->habit.plumb = uniform(r, 0.88f, 0.93f);
    r->habit.taper = 0.5f;

    const int deep = r->soil - water(r, between(r, 18, 26));
    float x = between(r, 28, 40), y = r->soil + 1, ang = 0;
    sow(r, x);
    const float deep_root = uniform(r, 0.55f, 0.9f) * room(r);
    root(r, x, SEED_Y(r) + 1, uniform(r, -0.1f, 0.1f), deep_root, 0, 1);
    float t = stalk(r, &x, &y, &ang, 0, deep + between(r, 3, 6), 1, 1, 4);

    // The stilt roots start in the foot of the trunk.
    const float lean = uniform(r, -0.1f, 0.1f);
    den(r, nearest(x) - 2, nearest(y) - 10, nearest(x) + 2, nearest(y));
    for (int i = between(r, 4, 7) - 1; i >= 0; i--) {
        // On alternate sides, in pairs each 3 pixels higher up the trunk and
        // leaving it at a wider angle, so that they do not cross.
        const float side = i % 2 ? -1 : 1, up = 3 * (i / 2);
        const float reach = (r->soil - y + up) * 1.3f + uniform(r, 30, 60);
        root(r, x + up * sine(lean) + side, y - up * cosine(lean),
             side * (0.75f + 0.07f * up + uniform(r, -0.08f, 0.08f)), reach, 0, t + 4 + i * 6);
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
        // During its long stand it drops seedlings: from the end of each
        // twig in turn one hangs and lengthens, comes away, falls to the
        // water and is lost there.
        const float on = (r->stage.summer - 0.1f - 0.25f * (twig + 1)) / 0.3f;
        if (on <= 0) {
            holds(r, 0.1f + 0.25f * (twig + 1));
        }
        if (on > 0 && on < 1) {
            r->astir = true;
            const int px = nearest(tx), py = nearest(ty) + 1;
            const int length = on < 0.35f ? 1 + (int)(3 * on / 0.35f) : 4;
            const float fall = on < 0.5f ? 0 : on < 0.85f ? (on - 0.5f) / 0.35f : 1;
            const int drop = (r->water - 5 - py) * fall;
            r->fading = on < 0.85f ? 0 : (on - 0.85f) / 0.15f;
            line(r, tip, tip, px, py + drop, px, py + drop + length - 1, 1);
            r->fading = 0;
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
#define MAX_MUSHROOMS 4
#define WEB_COLUMNS 9

// A knot of the web.
struct knot {
    uint8_t x, y;
    uint8_t reached; // the time the web got here, or 0 if it has not
};

// The web of a fungus under mushrooms standing at the xs in `at`, from left
// to right: threads from knot to knot of a net, six pixels by five, whose
// knots are each moved a little. It starts at the foot of the first mushroom
// and runs along under the others. Elsewhere a thread is likelier near a
// mushroom and in the upper horizons, and it only grows from a knot that the
// web has reached, at the time it got there, so that the web is always in one
// piece.
static void web(struct roots *r, const int at[], int mushrooms, struct knot low[WEB_COLUMNS]) {
    struct knot above[WEB_COLUMNS] = {0}, row[WEB_COLUMNS];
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
            if (row[i].reached) {
                low[i] = row[i];
            }
        }
    }
}

// Mushrooms: the web of a fungus through the topsoil, which spreads first,
// with strands that hang from it down through the horizons, and on it two
// to four big mushrooms of mixed sizes, side by side, as far apart as their
// sizes need, and none touching. They come up one after another, in no order
// of place, each as a pin that grows a stalk and a domed cap, so that a new
// one is still coming up when the first caps are full grown; the last of
// three or more is little more than half open in the end, and the one
// before it, if there are four, not quite open. They rot away in the autumn
// and others come up the next year, near where these were, while the web
// lasts.
static void mushroom(struct roots *r) {
    int at[MAX_MUSHROOMS], rx[MAX_MUSHROOMS], turn[MAX_MUSHROOMS];
    const int mushrooms = between(r, 2, MAX_MUSHROOMS);
    // How far each cap reaches to either side when it is full grown: they
    // are made to fit across the sheet with four clear columns between one
    // and the next, the widest giving way first.
    int wide = 0;
    for (int m = 0; m < mushrooms; m++) {
        rx[m] = between(r, 4, 8);
        turn[m] = m;
        wide += 2 * rx[m] + 5;
    }
    while (wide > 57) {
        int widest = 0;
        for (int m = 1; m < mushrooms; m++) {
            widest = rx[m] > rx[widest] ? m : widest;
        }
        rx[widest]--;
        wide -= 2;
    }
    at[0] = 8 + rx[0] + between(r, 0, 57 - wide);
    for (int m = 1; m < mushrooms; m++) {
        at[m] = at[m - 1] + rx[m - 1] + rx[m] + 5;
        // The turn in which each comes up is shuffled.
        const int other = between(r, 0, m), mine = turn[m];
        turn[m] = turn[other];
        turn[other] = mine;
    }
    struct knot low[WEB_COLUMNS] = {0};
    sown(r, at[0], r->soil + 2);
    web(r, at, mushrooms, low);
    // The strands hang straight down, each from the lowest knot of a column
    // of the web that goes no less deep than the columns next to it, so
    // that they keep clear of the web.
    struct habit *h = &r->habit;
    h->wander = uniform(r, 0.04f, 0.08f);
    h->kink = 0.5f;
    h->plumb = 0.8f;
    h->droop = 0.95f;
    h->branching = 0.15f;
    h->twig = 0.3f;
    h->spread = 1.1f;
    h->reach = 6;
    h->subsoil = 1;
    for (int i = 0; i < WEB_COLUMNS; i++) {
        const float span = uniform(r, 0.4f, 0.95f) * (BOTTOM - low[i].y);
        const float lean = uniform(r, -0.08f, 0.08f);
        const int left = i ? low[i - 1].y : 0, right = i < WEB_COLUMNS - 1 ? low[i + 1].y : 0;
        if (low[i].reached && low[i].y >= left && low[i].y >= right) {
            root(r, low[i].x, low[i].y, lean, span, 0, low[i].reached);
        }
    }
    // In its first year they stand where the web was laid for them. In a
    // later year they come up a little way along from there, all by as
    // much and each a little more or less, on a foot that runs back to its
    // place on the web, their sizes differ, and as often as not one of them
    // fails to come up.
    const int edge = W - 2 - at[mushrooms - 1] - rx[mushrooms - 1];
    const int along = nearest(varied(r, 6));
    const int shift = along < 7 - at[0] + rx[0] ? 7 - at[0] + rx[0] : along > edge ? edge : along;
    const int fails = r->vary ? (int)((r->vary >> 9) % (2 * mushrooms)) : -1;
    for (int m = 0; m < mushrooms; m++) {
        const int stands = at[m] + shift + nearest(varied(r, 1.4f));
        float x = stands, y = r->soil;
        // One that comes up late is not fully open when the plant is full
        // grown, and has taken less time over it. None comes up before the
        // web has got to its foot.
        const int late = mushrooms - 1 - turn[m];
        const float ripe = late == 0 && mushrooms > 2   ? 0.6f
                           : late == 1 && mushrooms > 3 ? 0.8f
                                                        : 1;
        const float t = 30 + abs(at[m] - at[0]) + turn[m] * 18;
        const int ry = between(r, 3, 5), tall = rx[m] + between(r, 1, 5);
        const int stem = tall < 12 ? tall : 12;
        const float lean = uniform(r, -0.08f, 0.08f);
        const float less = ripe * (1 - fabsf(varied(r, 0.25f)));
        const int across = 1 + (int)((rx[m] - 1) * less + 0.5f);
        const int high = 1 + (int)(((ry < rx[m] ? ry : rx[m]) - 1) * ripe + 0.5f);
        if (m == fails) {
            continue;
        }
        if (stands != at[m]) {
            line(r, t, t, stands, r->soil, at[m], r->soil + 1, 1);
        }
        joint(r, &x, &y, lean, 2 + (int)((stem - 2) * ripe + 0.5f), 2, t);
        const float swell = grown(r, t, 50 * ripe);
        if (swell > 0) {
            cap(r, nearest(r->tip_x), nearest(r->tip_y), 1 + (int)((across - 1) * swell + 0.5f),
                1 + (int)((high - 1) * swell + 0.5f), t);
        }
        // An open cap sheds its spores, which drift off as dust.
        for (int k = 0; k < 4; k++) {
            adrift(r, t + 50 * ripe, nearest(r->tip_x) + 2 * k - 3, nearest(r->tip_y) + 1,
                   1 + (m * 5 + k * 4) % 14, m + k, DUST_PUFF);
        }
    }
}

// More herbs, a shrub and a tree.

// An orchid: two round tubers side by side under the surface, the old one,
// which is there from the start and shrivels as the other fills, and a new
// one that swells, each on a neck
// from the foot of a short stock that grows up from them to the surface.
// From the sides of the stock ten wavy roots, which do not branch and have
// no twigs, fan out over the tubers, the lowest first: the lower ones soon
// curve down, and the upper ones run out further, so that they spread apart
// as they go. Above, a few strap leaves, and a tall spike with flowers up
// its top. The shoot dies back each winter, what is left of the old tuber
// goes, and the tubers change places from year to year.
static void orchid(struct roots *r) {
    struct habit *h = &r->habit;
    h->wander = uniform(r, 0.1f, 0.16f);
    h->kink = 0.5f;
    h->subsoil = 1;

    float x = between(r, 31, 37), y = r->soil + 1, ang = uniform(r, -0.04f, 0.04f);
    const int mid = x, base = r->soil + 2;
    sown(r, mid, base + 2);
    for (int row = 4; row >= 0; row--) {
        line(r, 5 - row, 5 - row, mid - 1, base + row, mid + 1, base + row, 1);
    }
    // The roots leave the stock closer together than roots can run, and
    // draw apart in a box round it that is reserved for them; one that is
    // not clear of the others where it leaves the box ends there.
    den(r, mid - 9, base, mid + 9, base + 8);
    for (int i = 0; i < 2; i++) {
        // In each year one of the two is the old one and the other the new
        // one, which swells as the shoot grows, where the last old one was.
        // As it fills, the old one shrivels to a third of its size, and
        // after the plant's prime that goes too.
        const int side = i ? 1 : -1, ry = between(r, 3, 4);
        const struct stage *s = &r->stage;
        const float t = i * 30;
        r->kept = true;
        const float fill = s->year ? s->spring : grown(r, 30, 50);
        r->kept = false;
        const float fat = (i + s->year) % 2 ? fill : (1 - 0.7f * fill) * (1 - s->wane);
        lump(r, mid + side * 4, base + 10 + ry, 3, ry);
        line(r, t, t, mid + side, base + 4, mid + side * 3, base + 9, 1);
        if (fat > 0) {
            const int now_ry = 1 + (int)((ry - 1) * fat + 0.5f);
            oval(r, mid + side * 4, base + 10 + now_ry, 1 + (int)(2 * fat + 0.5f), now_ry, t);
        }
    }
    for (int i = 0; i < 10; i++) {
        // A pair from each row of the stock, from the lowest up: the higher
        // a root leaves, the more nearly level it sets off and the slower it
        // is to turn down, so that none crosses another.
        const float out = i % 2 ? -1 : 1;
        const int rank = i / 2;
        const float span = uniform(r, 0.35f, 0.55f) * room(r);
        const float lean = uniform(r, -0.05f, 0.05f);
        h->plumb = 0.8f + 0.03f * rank;
        root(r, mid + out, base + 4 - rank, out * (1.2f + 0.08f * rank + lean), span, 0, 6 + i * 4);
    }

    const int leaves = between(r, 3, 5);
    for (int i = 0; i < leaves; i++) {
        const float out = (i / (float)(leaves - 1) * 2 - 1) * uniform(r, 0.8f, 1.1f);
        const int size = between(r, 12, 18);
        leaf(r, x, y, out, out * 0.01f, size, uniform(r, 1.8f, 2.4f), 0.2f, 8 + i * 6);
    }
    r->pinna = 2.5f;
    stalk(r, &x, &y, &ang, 0, between(r, 36, 46), 1, 0.6f, 26);
}

// Beetroot: a round root in outline, which swells, sitting on the surface,
// under a tuft of leaves. From under it a dense, twiggy fan of roots
// fills the topsoil, the outer ones nearly level, with laterals that hang
// from them and branch, and half of them go on far below that. The leaves
// die back in the winter and the root stays. It lives two years, and flowers
// in the second.
static void beetroot(struct roots *r) {
    fibrous(r);
    r->habit.branching = uniform(r, 0.6f, 0.9f);
    r->habit.again = 0.15f;
    r->habit.spread = 1.2f;
    r->habit.droop = 0.85f;
    r->habit.reach = uniform(r, 10, 18);
    r->habit.subsoil = 1;
    r->few = 0.5f;
    r->past = 2;
    r->splay = 0.9f;

    const int x = between(r, 28, 40), count = between(r, 12, 15);
    const float depth = uniform(r, 0.45f, 0.6f) * room(r);
    const float fan = uniform(r, 1.2f, 1.4f);
    crown(r, x, r->soil + 2, count, 2, fan, depth, 1);

    // In its second year the root is used up as the plant bolts, and is not
    // much more than half as big.
    r->kept = true;
    const float whole = grown(r, 0, 80);
    r->kept = false;
    const float uses = later(r);
    const float size = whole * (r->measuring ? 1 : 1 - 0.45f * grown(r, uses, 30));
    r->beyond = false;
    const int rx = 2 + (int)((between(r, 5, 6) - 2) * size + 0.5f), ry = 2 + (int)(3 * size + 0.5f);
    sown(r, x, r->soil - 1);
    oval(r, x, r->soil + 1 - ry, rx, ry, 0);
    // In its second year the leaves are less than half as long, and the
    // stalk stands well over them.
    r->less = r->stage.last ? 0.45f : 1;
    const int leaves = between(r, 4, 6);
    for (int i = 0; i < leaves; i++) {
        const float out = (i / (float)(leaves - 1) * 2 - 1) * uniform(r, 0.8f, 1.1f);
        const int length = between(r, 13, 19);
        leaf(r, x, r->soil - 2 * ry, out, out * 0.015f, length, uniform(r, 2.8f, 3.4f), 0.6f,
             4 + i * 8);
    }

    r->less = 1;

    // In its second year it bolts: a stalk from the top of the root, as tall
    // as there is room for, with flowering branches up it. The seed falls
    // from its tip.
    const float bolts = later(r);
    float bx = x, by = r->soil - 2 * ry, up = uniform(r, -0.1f, 0.1f);
    const int want = between(r, 24, 32), room = by - 4;
    r->pinna = 3.5f;
    stalk(r, &bx, &by, &up, 0, want < room ? want : room, 1, 0.35f, bolts + 4);
    r->head_x = nearest(bx);
    r->head_y = nearest(by);
}

// A cabbage: a round head, which swells, on a very short thick stem, with
// two or three outer leaves that spread from the foot of the stem and cup
// the head, in front of it. On the head the edge of a leaf that is wrapped
// over the front of it shows, and above that the edge of another behind it.
// From under the stem the roots spread level through the topsoil,
// far wider than the head, and those from the middle go deeper; laterals
// hang from them and branch. The outer leaves die back in the winter. It
// lives two years, and flowers in the second.
static void cabbage(struct roots *r) {
    fibrous(r);
    r->habit.plumb = 0.985f;
    r->habit.droop = 0.85f;
    r->habit.branching = uniform(r, 0.5f, 0.8f);
    r->habit.again = 0.15f;
    r->habit.spread = 1.2f;
    r->habit.reach = uniform(r, 8, 14);
    r->habit.subsoil = 1;

    float x = between(r, 30, 38), y = r->soil + 1;
    sow(r, x);
    const int count = between(r, 13, 16);
    const float depth = uniform(r, 0.55f, 0.8f) * room(r);
    const float fan = uniform(r, 1.35f, 1.5f);
    crown(r, x, SEED_Y(r) + 2, count, 3, fan, depth, 1);

    // The stem and the head last through the winter. In the plant's second
    // year the head opens as it bolts, and is not much more than half as big.
    const float foot_x = x, foot_y = y;
    const int stem = between(r, 2, 3);
    r->kept = true;
    const float t = joint(r, &x, &y, uniform(r, -0.05f, 0.05f), stem, 3, 6);
    const float whole = grown(r, t - 4, 90);
    r->kept = false;
    const float opens = later(r);
    const float size = whole * (r->measuring ? 1 : 1 - 0.45f * grown(r, opens, 30));
    r->beyond = false;
    const int rx = 2 + (int)((between(r, 9, 11) - 2) * size + 0.5f);
    const int ry = 2 + (int)((between(r, 7, 8) - 2) * size + 0.5f);
    const int mid = nearest(r->tip_x), top = nearest(r->tip_y) - 2 * ry;
    // From the front to the back, each thing hidden where it is behind what
    // came before it. First the outer leaves, which spread from the foot of
    // the stem and cup the head, and in the second year are shorter.
    r->behind = true;
    r->less = r->stage.last ? 0.6f : 1;
    for (int i = between(r, 2, 3) - 1; i >= 0; i--) {
        const float side = i % 2 ? -1 : 1;
        const int length = between(r, 13, 17) - 3 * (i / 2);
        const float bend = -side * uniform(r, 0.04f, 0.06f);
        front_leaf(r, foot_x, foot_y, side * (1.4f - 0.3f * (i / 2)), bend, length, 3.6f, 0.3f,
                   t + i * 8);
    }
    r->less = 1;
    // Then the head, and on it the edge of the leaf that is wrapped over the
    // front of it, which curves from its top out to the left and back in to
    // its foot. Behind the head is another leaf, of which only the edge
    // shows past it, up and to the left.
    r->kept = true;
    float from_x = mid, from_y = top;
    for (int k = 1; k <= 6 && rx > 5; k++) {
        const float to_x = mid + 0.45f * rx * sine(PI * k / 6);
        const float to_y = top + ry - ry * cosine(PI * k / 6);
        segment(r, 6, 6, from_x, from_y, to_x, to_y, 1);
        from_x = to_x;
        from_y = to_y;
    }
    if (size > 0) {
        front_oval(r, mid, top + ry, rx, ry, 6);
        oval(r, mid - rx / 3, top + ry - ry / 4, rx, ry, 6);
    }
    r->behind = r->kept = false;

    // It bolts: a stalk from the top of the stem, up through the head, as
    // tall as there is room for, with flowering branches up it. The seed
    // falls from its tip.
    const float bolts = later(r);
    float up = uniform(r, -0.08f, 0.08f);
    const int want = between(r, 22, 28), room = y - 4;
    r->pinna = 3;
    stalk(r, &x, &y, &up, 0, want < room ? want : room, 1, 0.5f, bolts + 4);
    r->head_x = nearest(x);
    r->head_y = nearest(y);
}

// The needles at the end of a pine's branch, at (x, y), which points at
// angle ang (0 is straight up): a tuft of three, which grows from time t.
static void needles(struct roots *r, float x, float y, float ang, float t) {
    for (int k = -1; k <= 1; k++) {
        segment(r, t, t + 3, x, y, x + 3 * sine(ang + k * 0.7f), y - 3 * cosine(ang + k * 0.7f), 1);
    }
}

// A young Scots pine: a straight trunk in joints that thicken, with a pair
// of nearly level branches at each, the lower ones longer, every branch and
// the leader ending in a tuft of needles. Below, level roots spread wide
// just under the surface from a short woody core that thickens with age,
// each with another forking from it, and
// from them long sinker roots drop straight down and branch. A taproot goes
// deep, and near the bottom two roots fork from it and spread out. In the
// years after its first it grows on into a tree, which keeps its needles all
// year. Its roots grow on as an oak's do, and its sinkers and the roots at
// the foot of the trunk thicken; when it dies its trunk is left in outline,
// its branches
// drop and it falls.
static void pine(struct roots *r) {
    struct habit *h = &r->habit;
    h->wander = uniform(r, 0.03f, 0.07f);
    h->kink = 0.5f;
    h->plumb = 0.8f;
    h->droop = 0.85f;
    h->branching = uniform(r, 0.15f, 0.3f);
    h->twig = uniform(r, 0.5f, 0.75f);
    h->spread = 1.3f;
    h->reach = uniform(r, 5, 9);
    h->taper = 1;
    h->subsoil = 1;
    r->girth = r->stage.tree * 12;

    float x = between(r, 30, 38), y = r->soil + 1, ang = uniform(r, -0.03f, 0.03f);
    const int mid = x, top = SEED_Y(r) + 2;
    sow(r, x);
    // A woody core under the seed, which grows down as a thread and thickens
    // with age.
    line(r, 1, 3, mid, top, mid, top + 2, 1 + (int)(2 * grown(r, 1, 70) + 0.5f));
    den(r, mid - 1, top, mid + 1, top + 3);
    const float reach = uniform(r, 0.85f, 1) * room(r);
    const float low = uniform(r, 0.7f, 0.78f), lower = uniform(r, 0.84f, 0.92f);
    const float side = either_side(r);
    ask_fork(r, reach * low, 0);
    ask_fork(r, reach * lower, 1);
    root(r, mid, top + 2, uniform(r, -0.08f, 0.08f), reach, 0, 3);
    h->plumb = 0.985f;
    h->branching = uniform(r, 0.5f, 0.8f);
    for (int i = 0; i < 2; i++) {
        const float span = uniform(r, 14, 24);
        fork_root(r, i, (i ? -side : side) * uniform(r, 1.1f, 1.3f), span, 0, 2);
    }
    // The level roots, whose laterals are the sinkers, which thicken as the
    // tree grows on.
    r->sinkers = true;
    h->branching = 1;
    h->again = 0.2f;
    h->reach = uniform(r, 24, 40);
    for (int i = 0; i < 4; i++) {
        const float out = i % 2 ? -1 : 1;
        const float span = uniform(r, 24, 34), fork = uniform(r, 16, 26);
        ask_fork(r, between(r, 4, 7), 2 + i);
        root(r, mid + out, top + i / 2 * 2, out * uniform(r, 1.4f, 1.5f), span, 0, 6 + i * 10);
        fork_root(r, 2 + i, out * uniform(r, 1, 1.2f), fork, 0, 6);
    }

    // As a sapling grows on into a tree its trunk thickens, the lower whorls
    // of branches die and drop, one after another, and the upper ones grow
    // on, with more needles: a crown at the top of a bare trunk. A dead
    // tree's other branches drop too, and its trunk falls over, towards the
    // wider side of the sheet; none of that goes under the ground.
    const struct stage *s = &r->stage;
    const int stout = (int)(2 * s->tree + 0.5f);
    ang += (x < W / 2 ? 1.45f : -1.45f) * s->topple;
    r->aloft = s->drop > 0;
    float t = joint(r, &x, &y, ang, between(r, 8, 10), 3 + stout, 6);
    const int whorls = between(r, 3, 4);
    for (int i = 0; i < whorls; i++) {
        const float dies = i < whorls - 2 ? (s->tree - 0.1f - 0.4f * i) * 3 : 0;
        for (int both = -1; both <= 1; both += 2) {
            float bx = x, by = y, out = both * uniform(r, 1.25f, 1.4f);
            const int span = between(r, 10, 12) - 2 * i;
            // A tree's branches shed winged seeds every summer, which spin
            // down and drift away.
            if (s->year) {
                adrift(r, 0, nearest(bx) + (int)(both * 6), nearest(by) - 1,
                       1 + (i * 4 + both + 1) % 10, i + both, WINGED);
            }
            const float fall = dies > s->drop ? dies : s->drop;
            r->fading = fall > 0 ? shed(r, fall < 1 ? fall : 1, span + 6, &bx, &by, &out) : 0;
            const float tip = stalk(r, &bx, &by, &out, -both * 0.02f, span, 1, 1, t + 2);
            needles(r, bx, by, out, tip);
            const float more = dies > 0 ? 0 : s->tree * 7;
            if (more >= 1) {
                const float end_x = bx + more * sine(out), end_y = by - more * cosine(out);
                segment(r, 0, 0, bx, by, end_x, end_y, 1);
                needles(r, end_x, end_y, out, 0);
            }
            r->fading = 0;
        }
        t = joint(r, &x, &y, ang, i < whorls - 1 ? between(r, 6, 8) : 5, 2 + (stout + 1) / 2,
                  t + 10);
    }
    needles(r, x, y, ang, t);
    r->sinkers = false;
    grow_on(r, mid, 44);
}

// Heather, drawn large: a low, dense shrub of thin stems that spread from
// the ground and curve up, twiggy in their outer halves. Its roots are a
// dense mat through the topsoil, wider than the sheet. They leave a short
// woody core under the seed, which grows down from it as a thread and
// thickens with age: a root to each side from each of four pixels of it, one
// under the other, the top ones level and each of the others steeper than
// the one above it, not kinked, with laterals where there is room for them
// between one and the next. They start closer together than roots can run,
// and draw apart in a box round the core that is reserved for them, so that
// the middle darkens as they grow out of it. They are laid from the lowest
// up, so that each has only to keep above the one before. From beside the
// foot of the core two roots go on down into the lower horizons, with fewer
// laterals, and each with a fork.
static void heather(struct roots *r) {
    struct habit *h = &r->habit;
    h->wander = uniform(r, 0.08f, 0.14f);
    h->droop = 0.93f;
    h->twig = uniform(r, 0.7f, 0.9f);
    h->spread = 1.2f;
    h->reach = uniform(r, 9, 13);
    h->subsoil = 1;

    const int x = between(r, 33, 39), top = SEED_Y(r) + 2;
    sow(r, x);
    // The core, and the box round it that the roots draw apart in.
    line(r, 1, 5, x, top, x, top + 4, 1 + (int)(2 * grown(r, 1, 70) + 0.5f));
    den(r, x - 5, top, x + 5, top + 6);
    for (int tier = 3; tier >= 0; tier--) {
        for (int i = 0; i < 2 && tier == 3; i++) {
            const float span = uniform(r, 0.35f, 0.6f) * room(r);
            const float ang = (i ? 0.12f : -0.12f) + uniform(r, -0.05f, 0.05f);
            h->plumb = 0.9f;
            h->branching = 0.4f;
            ask_fork(r, between(r, 14, 24), i);
            root(r, x + (i ? 1 : -1), top + 4, ang, span, 0, 14 + i * 8);
            fork_root(r, i, ang * 5, span * 0.5f, 0, 6);
        }
        h->plumb = 0.99f;
        h->branching = 1;
        for (int i = 0; i < 2; i++) {
            const float span = uniform(r, 38, 46) - 3 * tier;
            const float ang = uniform(r, 1.44f, 1.5f) - 0.26f * tier;
            root(r, x, top + tier, i ? ang : -ang, span, 0, 4 + tier * 6 + i * 3);
        }
    }

    // Half way through its long stand it is in flower, coming into it and
    // going out of it branch by branch.
    const float summer = r->stage.summer;
    r->bloom = summer < 0.5f ? 2.4f * summer - 0.2f : 2.2f - 2.4f * summer;
    // A branch is in flower or not as the bloom, in sixteenths, is more than
    // a whole number from 0 to 15 or not: so the picture changes only as it
    // passes one, the next above on the way up and the next below on the way
    // down, and after 15 on the way up next at 15 on the way down.
    const float level = r->bloom * 16, whole = level < 0 ? 0 : (int)level;
    const float above = whole < level ? whole + 1 : whole, below = above - 1;
    if (summer < 0.5f) {
        holds(r, above > 15 ? (2.2f - 15 / 16.0f) / 2.4f : (above / 16 + 0.2f) / 2.4f);
    } else if (below >= 0) {
        holds(r, (2.2f - (below > 15 ? 15 : below) / 16) / 2.4f);
    }
    r->pinna = 3;
    const int stems = between(r, 7, 8);
    for (int i = 0; i < stems; i++) {
        float sx = x, sy = r->soil + 1;
        float lean = (i / (float)(stems - 1) * 2 - 1) * 1.2f + uniform(r, -0.08f, 0.08f);
        const float bend = -lean * uniform(r, 0.01f, 0.025f);
        stalk(r, &sx, &sy, &lean, bend, between(r, 18, 26), 1, 0.4f, 6 + i * 5);
    }
}

// The head of a thistle on (x, y): a small ball with three bristles on it,
// which appears at time t. The bristles are its seeds, on their down: once
// the plant is full grown the wind takes them one by one, the outer end of
// each bristle first, and leaves the ball bare.
static void thistle_head(struct roots *r, int x, int y, float t) {
    const int head = r->heads++;
    oval(r, x, y - 2, 2, 2, t);
    for (int k = -2; k <= 2; k += 2) {
        adrift(r, t, x + k, y - 5, 2 + (head * 5 + k * 2 + 11) % 11, head + k, DOWNY);
        adrift(r, t, x + k, y - 6, 1 + (head * 5 + k * 2 + 4) % 11, head + k + 7, DOWNY);
    }
}

// A creeping thistle. A taproot goes down past everything else. Two runners
// leave it, one high up to one side and one lower to the other, run level,
// then turn down and hang, with laterals. Under the main shoot there is a
// tuft of short roots. The shoot is a stem with two spiny leaves, a head on
// top and another on a long side stalk. From a place well out along the upper
// runner a second, smaller shoot comes up, clear of the first.
static void thistle(struct roots *r) {
    deep_rooted(r);
    struct habit *h = &r->habit;
    h->plumb = 0.75f;
    h->branching = uniform(r, 0.2f, 0.35f);

    float x = between(r, 24, 44), y = r->soil + 1, ang = uniform(r, -0.04f, 0.04f);
    const int mid = x;
    sow(r, x);
    den(r, mid - 3, SEED_Y(r) + 2, mid + 3, SEED_Y(r) + 5);
    const float reach = uniform(r, 0.9f, 1) * room(r);
    const float high = uniform(r, 0.12f, 0.2f), low = uniform(r, 0.4f, 0.55f);
    const float to = mid < 34 ? 1 : -1;
    ask_fork(r, reach * high, 0);
    ask_fork(r, reach * low, 1);
    root(r, mid, SEED_Y(r) + 2, uniform(r, -0.05f, 0.05f), reach, 0, 1);
    h->plumb = 0.93f;
    h->branching = uniform(r, 0.5f, 0.8f);
    h->reach = uniform(r, 6, 12);
    const float upper = uniform(r, 0.45f, 0.7f) * room(r),
                under = uniform(r, 0.35f, 0.5f) * room(r);
    ask_fork(r, between(r, 16, 20), 2);
    ask_fork(r, 30, 3);
    fork_root(r, 0, to * 1.45f, upper, 0, 4);
    fork_root(r, 1, -to * 1.45f, under, 0, 4);
    h->reach = uniform(r, 4, 8);
    const float depth = uniform(r, 8, 14);
    for (int i = 0; i < 5; i++) {
        // Five short roots, one after the other from left to right, which
        // leave beside the taproot, under the seed, and draw apart in the
        // box that is reserved for them: one sideways to each side, and
        // three downwards between those.
        const float far = chance(r, 0.2f) ? 1.5f : 1;
        const float length =
            depth * uniform(r, 0.6f, 1) * far * (i % 4 ? i == 2 ? 1 : 0.85f : 0.7f);
        const float lean = uniform(r, -0.08f, 0.08f);
        root(r, mid + (i > 2) - (i < 2), SEED_Y(r) + 2,
             (i % 4 ? (i - 2) * 0.45f
              : i   ? 1.2f
                    : -1.2f) +
                 lean,
             length, 0, 12 + i * 3);
    }

    r->stage.droop = standing(r->stage.droop);
    r->teeth = 2;
    r->notch = 0.45f;
    float t = 6;
    for (int i = 0; i < 3; i++) {
        // A leaf at each of the two lower joints, the upper one on the side
        // of the second shoot, and opposite that one a head on a long side
        // stalk, well clear of the head on top.
        const float out = i % 2 ? to : -to;
        t = joint(r, &x, &y, ang, between(r, 7, 8), 2, t);
        ang += uniform(r, -0.06f, 0.06f);
        if (i < 2) {
            const int size = between(r, 8, 10);
            leaf(r, x, y, ang + out * uniform(r, 1, 1.2f), out * 0.02f, size, 2.6f, 0, t);
        }
        if (i == 1) {
            float hx = x, hy = y, lean = ang - to * uniform(r, 1, 1.2f);
            const float side = stalk(r, &hx, &hy, &lean, 0, between(r, 8, 10), 1, 1, t + 6);
            thistle_head(r, nearest(hx), nearest(hy), side);
        }
    }
    t = joint(r, &x, &y, ang, between(r, 4, 5), 1, t);
    thistle_head(r, nearest(x), nearest(y), t);

    // The second shoot, which is the last thing rolled for: it is not there
    // when the plant is only being measured, since the roots are not, but
    // it is lower than the first.
    const struct fork from = r->fork[2];
    if (!r->measuring && from.made) {
        float sx = from.x, sy = from.y, up = 0;
        const int rise = from.y - r->soil + between(r, 9, 13);
        // Its leaf is on the stalk a little below the top, wherever the
        // stalk has got to there. It first comes up when the runner has got
        // as far as where it leaves it, and in later years with the rest of
        // the shoot.
        const float start = r->stage.year ? 12 - 1.5f * (from.y - r->soil) : from.t + 10;
        const float joint = stalk(r, &sx, &sy, &up, 0, rise - 5, 1, 1, start);
        const float leaf_x = sx, leaf_y = sy;
        const float tip = stalk(r, &sx, &sy, &up, 0, 5, 1, 1, joint);
        const int size = between(r, 6, 8);
        leaf(r, leaf_x, leaf_y, -to * uniform(r, 0.9f, 1.2f), 0, size, 2.4f, 0, tip - 6);
        thistle_head(r, nearest(sx), nearest(sy), tip);
    }
    // In the spring after its first a third shoot comes up, from a place
    // further out along the same runner if that got so far, and is clear of
    // the other shoots and of the sides of the sheet: its stalk rises
    // to the surface, and it shows when the rest of the shoot is most of the
    // way regrown; in the year after, with the rest.
    const struct fork far = r->fork[3];
    const bool apart = abs(far.x - mid) > 11 && (!from.made || abs(far.x - from.x) > 11);
    if (!r->measuring && far.made && far.y > r->soil + 2 && apart && far.x > LEFT + 6 &&
        far.x < RIGHT - 6) {
        const float rises = LATE + 1 + 0.4f * GROWS_ON;
        const float late = r->stage.year > 1 ? 12 : 3 + 0.8f * (r->full - 3);
        float sx = far.x, sy = r->soil + 1, up = 0;
        segment(r, LATE + 1, rises, far.x, far.y, sx, sy, 1);
        const int rise = between(r, 8, 10);
        const float tip = stalk(r, &sx, &sy, &up, 0, rise, 1, 1, due(r, rises) ? late : 1e9f);
        const int size = between(r, 5, 7);
        leaf(r, sx, sy + 2, to * uniform(r, 0.9f, 1.2f), 0, size, 2.4f, 0, tip - 6);
        thistle_head(r, nearest(sx), nearest(sy), tip);
    }
}

// Horsetail, in a pond that fills the sheet down to a strip of mud at the
// bottom: a rhizome that lies level on the mud, with a small tuft of short
// roots at every node. From the nodes thin stems rise in joints up through
// the deep water and most of as far again above it, all swaying the same
// way. The lower joints, under water, are short and each has a whorl of
// branches, the lowest the longest, though a stem may have none; the rest
// of the stem is bare, with longer joints and only a tick at each, and none
// on the last of it, which ends in a point.
static void horsetail(struct roots *r) {
    fibrous(r);
    r->habit.reach = uniform(r, 3, 6);
    const int mud = between(r, 26, 30);
    r->mud = r->bed ? r->bed : mud;

    const int deep = r->soil - water(r, between(r, 50, 58));
    const int dir = either_side(r), nodes = between(r, 4, 5), gap = between(r, 8, 9);
    const int from = dir > 0 ? LEFT + 4 : RIGHT - 4, y = r->soil;
    const int to = from + dir * (nodes * gap - 2);
    sown(r, from, y + 1);
    r->kept = true;
    line(r, 1, 1 + nodes * gap, from, y, to, y, 2);
    r->kept = false;
    den(r, from < to ? from : to, y, (from < to ? to : from) + 1, y + 1);
    const int above = between(r, 38, 46);
    const float sway = uniform(r, -0.003f, 0.003f);
    for (int i = 0; i < nodes; i++) {
        const int at = from + dir * (2 + i * gap);
        float t = 3 + i * gap;
        tuft(r, at, y + 1, 3, 1, false, 0.5f, uniform(r, 8, 18), t + 2);
        if (i == nodes - 1 && chance(r, 0.5f)) {
            continue;
        }
        float sx = at, sy = y - 1, lean = uniform(r, -0.02f, 0.02f);
        const int tall = deep + above - between(r, 0, 16);
        const int most = between(r, deep / 8, deep / 5);
        const int whorls = chance(r, 0.2f) ? 0 : most;
        for (int j = 0, rest = tall; rest > 0; j++) {
            const int length = j < whorls ? 4 : rest < 9 ? rest : 6;
            rest -= length;
            t = joint(r, &sx, &sy, lean, length, 1, t);
            lean += sway;
            const int jx = nearest(sx), jy = nearest(sy);
            if (j < whorls) {
                // A whorl: a branch to either side, shorter the higher up,
                // and at the top only a pixel.
                const int out = 3 - j * 3 / whorls;
                for (int both = -1; both <= 1; both += 2) {
                    line(r, t, t + out, jx + both, jy, jx + both * out, jy - (out > 1), 1);
                }
            } else if (rest > 14) {
                dot(r, t, jx + (j % 2 ? 1 : -1), jy);
            }
        }
        // The tip of a full-grown stem sheds spores, which drift off as dust.
        for (int k = 0; k < 4; k++) {
            adrift(r, t, nearest(sx), nearest(sy), 1 + (i * 3 + k * 4) % 14, i + k, DUST_PUFF);
        }
    }

    // In the springs after its first the rhizome creeps on, as far as two
    // more nodes or the side of the sheet. Each new node roots when the
    // rhizome gets to it, and a stem comes up from it with a whorl at each
    // of its first joints, as far on in its growth as the others are then,
    // as it does again every year after.
    const int room = (dir > 0 ? EDGE_RIGHT - to : to - EDGE_LEFT) - 3;
    const int on = room < 2 * gap + 2 ? room : 2 * gap + 2;
    if (on > 0) {
        line(r, LATE + 1, LATE + GROWS_ON, to, y, to + dir * on, y, 2);
        den(r, dir > 0 ? to : to - on, y, (dir > 0 ? to + on : to) + 1, y + 1);
    }
    for (int k = 0; k < 2 && 4 + k * gap <= on; k++) {
        const int at = to + dir * (4 + k * gap);
        const float got = (4.0f + k * gap) / on, reaches = LATE + 1 + (GROWS_ON - 1) * got;
        const float shoots =
            due(r, reaches) ? 2 + (2 * got - (int)(2 * got - 0.001f)) * (r->full - 2) : 1e9f;
        const float span = uniform(r, 8, 18);
        tuft(r, at, y + 1, 3, 1, false, 0.5f, span, reaches + 2);
        float sx = at, sy = y - 1, lean = uniform(r, -0.02f, 0.02f), t = shoots;
        for (int j = 0, rest = deep + above - between(r, 4, 20); rest > 0; j++) {
            const int length = j < 6 ? 4 : rest < 9 ? rest : 6;
            rest -= length;
            t = joint(r, &sx, &sy, lean, length, 1, t);
            lean += sway;
            for (int both = -1; both <= 1 && j < 6; both += 2) {
                line(r, t, t + 2, nearest(sx) + both, nearest(sy), nearest(sx) + both * (3 - j / 2),
                     nearest(sy) - (j < 4), 1);
            }
        }
    }
}

// The kinds of plant, in the order in which they are numbered.
static void (*const kinds[])(struct roots *r) = {
    dandelion, ribwort,  sunflower,  carrot, beetroot,  potato,  onion,    snowflake,
    orchid,    ryegrass, couch,      maize,  bean,      cabbage, thistle,  oak,
    pine,      heather,  water_lily, fern,   horsetail, cactus,  mangrove, mushroom,
};

// How a kind of plant lives, after it has first grown.
struct life {
    uint8_t years; // how many growing seasons it has
    uint8_t stand; // how long it stands full grown in each
    uint8_t bud;   // the time, by the shoot's clock, that a shoot dies back to
    uint8_t ways;  // what it does between one season and the next
    uint8_t seed;  // what it sheds, for the next plant to grow from
};

// What a plant sheds: a seed, drawn like one that is sown; one that comes
// down on its down, or on its wing, from a plant whose other seeds go off on
// the wind, which drops none in the years that are not its last; a spore, a
// single pixel, from one whose other spores go off as dust, likewise; an
// acorn; a small bulb; a small tuber; or a spore from a plant that only
// drops them.
enum { SEED, DOWN, WING, DUST, ACORN, BULB, TUBER, SPORE };

// The ways. A plant that dies back loses its shoot each winter and regrows
// it in spring from what it keeps underground; a fungus's mushrooms rot away
// instead, and come up again. A tree grows on year by year, and when it dies
// it drops its branches and falls. An evergreen has no autumn or winter. A
// stiff plant does not sag as it dies. A plant that spreads grows on in the
// springs after its first, as a tree does in the summers.
#define DIES_BACK 1
#define ROTS 2
#define TREE 4
#define EVERGREEN 8
#define STIFF 16
#define SPREADS 32

// The lives of the kinds, in the same order. The sunflower, potato, maize and
// bean live one year. The carrot, beetroot, onion and cabbage live two, and
// flower in the second. The other herbs, the water plants and the fern live
// three, dying back each winter, and the fungus fruits in three. The oak
// lives six years and the pine seven, which their years are shorter for; the
// heather, cactus and mangrove live one long one.
static const struct life lives[] = {
    {3, 10, 3, DIES_BACK | SPREADS, DOWN},      // dandelion
    {3, 10, 3, DIES_BACK | SPREADS, SEED},      // ribwort
    {1, 8, 0, 0, SEED},                         // sunflower
    {2, 10, 3, DIES_BACK, SEED},                // carrot
    {2, 10, 3, DIES_BACK, SEED},                // beetroot
    {1, 8, 0, 0, TUBER},                        // potato
    {2, 10, 3, DIES_BACK, BULB},                // onion
    {3, 10, 1, DIES_BACK | SPREADS, BULB},      // snowflake
    {3, 10, 3, DIES_BACK, SPORE},               // orchid
    {3, 10, 3, DIES_BACK | SPREADS, SEED},      // ryegrass
    {3, 10, 3, DIES_BACK | SPREADS, SEED},      // couch
    {1, 8, 0, 0, SEED},                         // maize
    {1, 8, 0, 0, SEED},                         // bean
    {2, 10, 3, DIES_BACK, SEED},                // cabbage
    {3, 10, 3, DIES_BACK | SPREADS, DOWN},      // thistle
    {6, 6, 0, TREE | STIFF, ACORN},             // oak
    {7, 36, 0, TREE | STIFF | EVERGREEN, WING}, // pine
    {1, 100, 0, 0, SEED},                       // heather
    {3, 10, 3, DIES_BACK | SPREADS, SEED},      // water lily
    {3, 10, 3, DIES_BACK | SPREADS, DUST},      // fern
    {3, 10, 2, DIES_BACK | SPREADS, DUST},      // horsetail
    {1, 100, 0, STIFF, SEED},                   // cactus
    {1, 100, 0, STIFF, SEED},                   // mangrove
    {3, 12, 28, ROTS | STIFF, DUST},            // mushroom
};

// The soil surface while the shoot is being measured, and the highest and
// lowest that it can be on the sheet.
#define TRIAL_SOIL 100
#define MIN_SOIL 22
#define MAX_SOIL 68

// What is settled about a plant before it is drawn.
struct plan {
    void (*grow)(struct roots *r);
    const struct life *life;
    uint32_t rng, under;    // what its random numbers start from
    bool three;             // whether its soil has a B horizon
    float topsoil, subsoil; // how much of their room the A and B horizons take
    int soil, mud;          // where its soil surface is
    float full, over;       // when its shoot is full grown, and its last year's
    float last;             // when all of it is, as far as is known
    int top_x, top_y;       // the top of its shoot
    int sown_x, depth;      // where it is sown, and how far under the surface
    int way;                // and which way round what it is sown as lies
    int pond;               // how deep its water is, if it has any
};

// What a plant sheds, from which the next one grows: a seed, drawn like one
// that is sown, or what else its kind sheds, as that plant is sown with. It
// swells from a pixel where it leaves the plant, which is the top of the
// shoot unless the plant says otherwise, and falls from there, faster as it
// goes and wavering, blown as far to one side as the place where the next
// plant is sown. There it lands, on the ground or on the water, and from
// there it sinks, slowly, to the depth at which that plant starts. What a
// plant sheds in a year that is not its last falls wide of that place, and
// rots away once it has sunk in. From a plant whose seeds go off on the wind
// it is one of those that comes back down: a pixel under its down, or beside
// its wing, which the wind lifts and carries off before it curves down to
// that place, and which loses its down or its wing once it has landed and
// swells into a seed there.
static void shed_seed(struct roots *r, const struct plan *plan, const struct plan *next) {
    static const int8_t shape[8][2] = {{0, 0},   {-1, 0}, {-2, 0}, {1, 0},
                                       {-1, -1}, {0, -1}, {-1, 1}, {0, 1}};
    const float fall = r->stage.flight, lost = r->stage.lost, rot = r->stage.rot;
    const float sink = r->stage.sink;
    const int sheds = plan->life->seed;
    const bool flies = sheds == DOWN || sheds == WING;
    if (fall <= 0 || lost >= 1 || ((flies || sheds == DUST) && r->stage.stray != 0)) {
        return;
    }
    const int from_x = r->head_y ? r->head_x : plan->top_x;
    const int from_y = r->head_y ? r->head_y : plan->top_y;
    const float land = (r->water ? r->water : r->soil) - 2;
    const float aim = next->sown_x + r->stage.stray;
    float to_x = aim < 9 ? 9 : aim > W - 5 ? W - 5 : aim;
    float to_y = land + (r->soil + next->depth - land) * sink;
    if (fall < 1) {
        to_x = from_x + (to_x - from_x) * fall + 2.5f * (1 - fall) * sine(3 * PI * fall);
        to_y = from_y + (land - from_y) * fall * fall;
        if (flies) {
            // The wind has it first: it lifts and is carried off to the
            // right, and curves back down.
            to_x += 8 * sine(PI * fall);
            to_y -= 12 * sine(PI * fall) * (1 - fall);
        }
    }
    const int x = nearest(to_x), y = nearest(to_y);
    // One on the wind is a pixel until it has landed, and then swells into
    // a seed; another swells where it leaves the plant.
    const int kind = flies ? (sink < 0.05f ? SPORE : SEED) : fall < 0.1f ? SPORE : sheds;
    // One that comes to nothing rots where it lies, as a plant does.
    r->kept = true;
    r->plain = lost <= 0;
    r->fading = lost;
    r->stage.rot = lost > 0 ? 0.5f + lost : rot;
    if (kind == ACORN) {
        acorn(r, x, y, next->way);
    } else if (kind == BULB) {
        oval(r, x, y, 1, 2, 0);
        dot(r, 0, x, y - 3);
    } else if (kind == TUBER) {
        oval(r, x, y, 2, 1, 0);
    }
    for (int i = 0; i < (kind == SEED ? 8 : kind == SPORE || kind == DUST ? 1 : 0); i++) {
        plot(r, x + shape[i][0], y + shape[i][1]);
    }
    if (flies && sink < 0.1f) {
        // Its down is a tick over it, and its wing a pixel beside it,
        // which it keeps until it has landed.
        plot(r, x + (sheds == WING), y - (sheds == DOWN));
    }
    r->plain = r->kept = false;
    r->fading = 0;
    r->stage.rot = rot;
}

// One pass over a plant at a stage of its life: -1 to measure its shoot,
// which plots nothing, 0 for all of it but what branches from its main roots,
// and for its sheet and the seed that it sheds, 1 for the laterals and 2 for
// the twigs. A pass that draws the roots from notes is the first, and draws
// what the others would.
static void go_over(struct roots *r, const struct plan *plan, const struct stage *stage, int pass,
                    const struct plan *next, roots_plot_fn plot_fn, void *arg) {
    const bool measuring = pass < 0;
    *r = (struct roots){
        .rng = plan->rng,
        .under = plan->under,
        .measuring = measuring,
        .pass = pass > 0 ? pass : 0,
        .top = TRIAL_SOIL,
        .soil = plan->soil,
        .den = NOWHERE,
        .now = measuring ? 1e9f : stage->now,
        .age = measuring ? 1e9f : stage->age,
        .last = plan->last,
        .full = plan->full,
        .over = plan->over,
        .plot = plot_fn,
        .arg = arg,
        .pinna = 5,
        .few = 0.2f,
        .past = 1.5f,
        .until = 1e9f,
        .lean = plan->sown_x < W / 2 ? 1 : -1,
        .pond = plan->pond,
        .bed = plan->mud,
        .tall = plan->soil - plan->top_y,
        .less = 1,
    };
    if (!measuring && stage->year && plan->life->ways & (DIES_BACK | ROTS)) {
        r->vary = mix(plan->rng + stage->year * 0x632be5abu);
    }
    if (!measuring) {
        r->stage = *stage;
        // Each horizon is at least 20 pixels deep, and the C horizon at
        // least 30, so that all of them show.
        const int room = H - 30 - r->soil - (plan->three ? 40 : 20);
        r->below_a = r->soil + 20 + (int)(plan->topsoil * (room + 0.99f));
        r->below_b = r->below_a;
        if (plan->three) {
            r->below_b += 20 + (int)(plan->subsoil * (r->soil + room + 20.99f - r->below_a));
        }
        if (plan->mud) {
            // A strip of mud has no room for horizons: it is all A.
            r->below_a = r->below_b = H;
        }
    }
    if (pass == 0) {
        for (int y = 0; y < H; y++) {
            for (unsigned i = 0; i < sizeof(taken[0]); i++) {
                taken[y][i] = 0;
            }
        }
        // And how far each root got.
        for (unsigned i = 0; i < sizeof(reached); i++) {
            reached[i] = 0;
        }
    }
    laid.nth = 0;
    laid.chain = laid.surface = laid.near = laid.over = 0;
    laid.above = laid.most = r->last;
    plan->grow(r);
    if (laid.how == NOTED && !measuring) {
        // What branches from the roots is laid with all that the first pass
        // left: how far up it comes against that is known after the last.
        laid.roots[pass] = laid.nth;
        laid.from[pass][laid.nth] = laid.marks;
        for (int i = 0; i < 4 && !pass; i++) {
            laid.sign[laid.nth] = laid.chain;
            laid.ends[i] = fronted(i);
        }
        if (pass == 2) {
            laid.front[laid.roots[0]] = laid.ends[reach(r, laid.shallow)];
        }
    } else if (laid.how == REPEATED && !laid.broken) {
        // All has to be as it was when the notes were made, to the end.
        const uint32_t front = laid.front[laid.expect];
        const bool same = laid.sign[laid.expect] == laid.chain && front == fronted(front & 3);
        laid.broken = laid.nth != laid.expect || (laid.expect && !same);
        if (!laid.broken && laid.expect) {
            repeat_rest(r);
        }
    }
    r->aloft = false;
    if (pass == 0) {
        sheet(r);
        shed_seed(r, plan, next);
    }
}

// Settles the plant with this seed, of this generation, measuring its shoot.
//
// A plant's kind and the make-up of its soil come from the seed alone, so
// they are the same for all its generations. The soil's A horizon can be
// thin or deep, and on one sheet in three there is a B horizon under it; how
// much of the room there is for them they take up is settled before the
// plant, like the gap to leave above it. The plant itself is rolled for
// afresh in each generation, the first with the numbers that follow those.
//
// The first plant of the line settles the ground for all of them. Its soil
// surface goes just far enough down the sheet for its shoot, full grown, to
// fit above it, which a trial run without roots finds out, and how long the
// shoot takes to grow, which the roots keep pace with. Under a low plant it
// goes a little further down than that, by an amount that differs from sheet
// to sheet, and it always stays high enough to leave the roots room. A plant
// whose pond fills the sheet says instead how deep the mud under it is, and
// the soil surface goes that far above the bottom of the sheet. A pond is as
// deep as the first plant's.
//
// So a later generation is first measured as its line's first plant, for
// the ground, and then as itself. If its shoot does not fit above that
// ground it is rolled for again, up to TRIES times in all, and if none of
// those fits, its shoot is rolled for as the first plant's was, which does:
// then it is that shoot again, over roots of its own.
#define TRIES 12
static void survey(struct roots *r, uint32_t seed, uint32_t generation, struct plan *plan) {
    r->rng = mix(seed);
    const int kind = between(r, 0, sizeof(kinds) / sizeof(kinds[0]) - 1);
    const bool three = between(r, 0, 2) == 0;
    const float topsoil = uniform(r, 0, 1), subsoil = uniform(r, 0, 1);
    const int gap = between(r, 2, 5), low = MIN_SOIL + between(r, 0, 5);
    const uint32_t rng = r->rng;
    int soil = 0, mud = 0, pond = 0;
    for (int go = generation ? -1 : 0;; go++) {
        const bool first = go < 0 || !generation;
        const uint32_t own = mix(rng + generation * 0x9e3779b9u + go * 0x7f4a7c15u);
        *plan = (struct plan){
            .grow = kinds[kind],
            .life = &lives[kind],
            .rng = first || go == TRIES ? rng : own,
            .under = mix(~seed + generation * 0x85ebca6bu),
            .three = three,
            .topsoil = topsoil,
            .subsoil = subsoil,
            .soil = TRIAL_SOIL,
            .mud = mud,
            .pond = pond,
        };
        go_over(r, plan, 0, -1, 0, 0, 0);
        const int needs = TRIAL_SOIL - r->top + gap;
        if (first) {
            soil = r->mud ? H - r->mud : needs < low ? low : needs > MAX_SOIL ? MAX_SOIL : needs;
            mud = r->mud;
            pond = r->pond;
        }
        if (!generation || (!first && (needs <= soil || mud || go == TRIES))) {
            break;
        }
    }
    plan->soil = soil;
    plan->mud = mud;
    plan->pond = pond;
    plan->full = plan->last = r->last;
    plan->over = r->over;
    plan->top_x = r->top_x;
    plan->top_y = r->top - TRIAL_SOIL + soil;
    plan->sown_x = r->sown_x;
    plan->depth = r->sown_y - TRIAL_SOIL;
    plan->way = r->way;
}

// How far time t is through the `span` that begins at *at, from 0 to 1.
// Moves *at on to the end of it.
static float through(float *at, float span, float t) {
    const float from = *at;
    *at += span;
    return t <= from ? 0 : t >= *at ? 1 : (t - from) / span;
}

// Finds the stage of its life that a plant is at by time t, and returns the
// time at which its life is over.
//
// Its first year is the growth that it is planned with, and then it stands
// full grown for a while. If it has more years, each of them ends in an
// autumn, in which its leaves fall and its stems sag, and a winter, and the
// next begins with a spring. A plant that dies back does so after the autumn:
// its shoot's clock runs back to where its bud is, fast, and in spring
// forward again, on to what it puts up only in its last year, if anything. A
// fungus's mushrooms sink and crumble instead, and its clock is put back in
// the winter, unseen. A tree keeps its wood, comes into leaf in the spring
// and grows on through each summer after its first; an evergreen does that
// with no autumn, winter or spring between.
//
// In the last summer the plant sheds its seed, which falls to the ground, or
// the water, and sinks slowly to where it will grow. Then the leaves fall for
// the last time, a tree's branches drop and its trunk falls, and what is left
// above ground sinks and crumbles while the roots rot. Last, the bare sheet
// gives way to the next plant's.
static float course(const struct plan *plan, float t, struct stage *s) {
    const struct life *life = plan->life;
    const bool herb = life->ways & (DIES_BACK | ROTS), tree = life->ways & TREE;
    const float bud = life->bud, full = plan->full;
    const float haste = life->ways & ROTS ? FLUSH : REGROW;
    const float fly = 6 + 0.25f * (plan->soil - plan->top_y);
    float at = plan->last, from, quiet = 0;
    *s = (struct stage){.now = t, .age = t, .calm = t};
    for (int year = 0;; year++) {
        const bool last = year == life->years - 1;
        const float top = last && plan->over > full ? plan->over : full;
        if (year) {
            const float first = (full - bud) / haste, span = first + (top - full) / BOLT;
            from = at;
            const float lasts = herb ? span : life->ways & EVERGREEN ? 0 : SPRING;
            const float spring = through(&at, lasts, t);
            if (t >= from) {
                s->year = year;
                s->last = last;
                s->spring = spring;
                s->wind = 0;
                if (life->ways & SPREADS) {
                    s->tree = (year - 1 + spring) / (life->years - 1);
                }
                s->wane = s->autumn = s->droop = s->slump = s->fade = 0;
                if (herb) {
                    const float on = spring * span;
                    s->now = on < first ? bud + on * haste : full + (on - first) * BOLT;
                }
            }
        }
        from = at;
        const float summer = through(&at, life->stand, t);
        if (t >= from) {
            s->summer = summer;
            s->wind = t - from;
            s->rest = t < at ? at - t : 0;
        }
        if (tree && year && t >= from) {
            s->tree = (year - 1 + summer) / (life->years - 1);
        }
        // In every year that it flowers but the last, it sheds a seed that
        // comes to nothing: it falls wide, sinks in and rots. A plant with
        // two years flowers in the second, and a tree not as a sapling.
        float on = life->ways & EVERGREEN ? at - 0.5f * life->stand : at;
        const bool sheds = !last && (tree ? year > 0 : life->years > 2);
        // While it stands full grown nothing changes, once the seed of the
        // year before is gone and until this year's falls, unless it is a
        // tree growing on.
        const float stands = sheds && on < at ? on : at;
        if (t >= from && t < stands && t >= quiet && !(tree && year)) {
            s->calm = stands;
        }
        if (last) {
            break;
        }
        if (sheds && t > on) {
            s->flight = through(&on, fly, t);
            s->sink = through(&on, 16, t);
            s->lost = through(&on, 8, t);
            s->stray = (year % 2 ? -1 : 1) * (7 + 4 * year);
        }
        quiet = sheds ? on + fly + 24 : quiet;
        if (life->ways & EVERGREEN) {
            continue;
        }
        from = at;
        const float autumn = through(&at, AUTUMN, t);
        if (t >= from) {
            s->autumn = autumn;
            s->droop = life->ways & STIFF ? 0 : autumn;
            s->wane = autumn * 0.5f;
        }
        from = at;
        if (life->ways & DIES_BACK) {
            // In its first year the shoot may have gone on growing for as
            // long as the roots did.
            const float most = year ? top : plan->last;
            const float back = through(&at, (most - bud) / RETREAT, t);
            if (t >= from) {
                s->now = most - (most - bud) * back;
                s->wane = 0.5f + 0.5f * back;
            }
        } else if (life->ways & ROTS) {
            const float rotted = through(&at, AUTUMN, t);
            if (t >= from) {
                s->slump = s->fade = rotted;
            }
        }
        from = at;
        through(&at, WINTER, t);
        if (t >= from) {
            s->wane = 1;
            s->now = herb ? bud : s->now;
        }
        // Nor does anything change in the winter.
        if (t >= from && t < at && t >= quiet) {
            s->calm = at;
        }
    }
    from = at;
    const float flight = through(&at, fly, t);
    const float landed = at;
    if (t > from) {
        s->flight = flight;
        s->stray = s->lost = 0;
    }
    from = at;
    const float autumn = through(&at, AUTUMN, t);
    if (t >= from) {
        s->autumn = autumn;
        s->droop = life->ways & STIFF ? 0 : autumn;
    }
    if (tree) {
        s->drop = through(&at, DROP, t);
        const float fall = through(&at, FALL, t);
        s->topple = fall * fall;
    }
    const float dying = through(&at, DEATH, t);
    s->fade = dying > s->fade ? dying : s->fade;
    s->slump = tree ? 0 : dying;
    s->rot = dying * 1.5f;
    if (t > from) {
        s->sink = t <= landed ? 0 : t >= at ? 1 : (t - landed) / (at - landed);
    }
    s->blend = through(&at, FALLOW, t);
    return at;
}

// What is settled about the plant that was drawn last, which is the same at
// every time of its life and takes many passes over it to find out, kept
// for the next picture of it: the plant as it is surveyed; when all of it
// is full grown, once its roots have been laid unseen to find that out; and
// the next generation as it is surveyed, once this one has shed its seed.
// The roots are kept too, as they were laid: see `laid`.
static struct {
    uint32_t seed, generation;
    bool known, laid, heir;
    float last;
    struct plan plan, next;
} kept;

// The three passes over a plant at a stage of its life, with its roots laid,
// and noted too if `how` is NOTED. Passes that find out as they go when all
// of the plant is full grown say so in the plan.
static void lay(struct roots *r, struct plan *plan, const struct stage *stage, int how,
                bool finding, const struct plan *next, roots_plot_fn plot, void *arg) {
    for (int i = 0; i < 3; i++) {
        laid.how = how;
        go_over(r, plan, stage, i, next, plot, arg);
        laid.how = GROWN;
        if (finding) {
            plan->last = r->last;
        }
    }
}

// Draws a plant, as roots_draw() does, with working state that the caller
// keeps: the plant, what is settled about it and about the next generation,
// and the stages that the two are at.
static struct roots_life render(struct roots *r, struct plan plans[2], struct stage stages[2],
                                uint32_t seed, uint32_t generation, float t, roots_plot_fn plot,
                                void *arg) {
    struct plan *plan = &plans[0], *next = &plans[1];
    struct stage *stage = &stages[0], *sown = &stages[1];
    if (!kept.known || kept.seed != seed || kept.generation != generation) {
        // Another plant: but if it is the next generation of the last one,
        // that may have been surveyed already.
        if (kept.known && kept.heir && kept.seed == seed && kept.generation + 1 == generation) {
            kept.plan = kept.next;
        } else {
            survey(r, seed, generation, &kept.plan);
        }
        kept.seed = seed;
        kept.generation = generation;
        kept.known = true;
        kept.laid = kept.heir = false;
        laid.kept = laid.never = laid.again = false;
        laid.breaks = 0;
    }
    *plan = kept.plan;
    // A plant whose shoot is still growing is drawn as it grows. After that
    // its life goes by the time at which the rest of it is full grown, which
    // only laying its roots finds out: so they are laid once unseen, for
    // that, which is kept, and then the plant is drawn as it is at that
    // stage of its life.
    const bool growing = t <= plan->full;
    float ends = 0, still = t;
    *stage = (struct stage){.now = t, .age = t};
    if (!growing) {
        if (!kept.laid) {
            lay(r, plan, stage, GROWN, true, 0, nothing, arg);
            kept.last = plan->last;
            kept.laid = true;
        }
        plan->last = kept.last;
        ends = course(plan, t, stage);
        // The seed falls to where the next plant is sown, which is the next
        // generation's to say.
        if (stage->flight > 0 && stage->lost < 1) {
            if (!kept.heir) {
                survey(r, seed, generation + 1, &kept.next);
                kept.heir = true;
            }
            *next = kept.next;
        }
    }
    if (growing || t < ends) {
        // If there are notes of its roots that will do, or it has none by
        // now, one pass draws it.
        const bool bare = stage->rot >= 1.5f;
        bool done = false;
        if (bare || (laid.kept && laid.growing == growing)) {
            laid.how = REPEATED;
            laid.expect = bare ? 0 : laid.roots[0];
            laid.broken = false;
            go_over(r, plan, stage, 0, growing ? 0 : next, plot, arg);
            laid.how = GROWN;
            done = !laid.broken;
            if (!bare) {
                laid.breaks = done ? 0 : laid.breaks + (laid.breaks < 255);
            }
        }
        if (done && growing) {
            plan->last = laid.last;
        }
        if (!done) {
            // The roots are laid afresh, and noted as they are, unless that
            // has been of no use, when it is tried again only now and then.
            const bool tried = laid.breaks < 4 || laid.breaks % 16 == 0;
            const bool noting = laid.again && !laid.never && tried;
            laid.breaks = laid.breaks < 4 ? laid.breaks : laid.breaks < 255 ? laid.breaks + 1 : 16;
            laid.kept = laid.spoilt = false;
            laid.growing = growing;
            laid.marks = laid.times = 0;
            laid.shallow = H - 1;
            lay(r, plan, stage, noting ? NOTED : GROWN, growing, growing ? 0 : next, plot, arg);
            if (noting) {
                laid.never = laid.spoilt;
                laid.kept = !laid.spoilt;
                laid.last = plan->last;
            }
        }
        // The picture stays as it is while the plant's stage does, if
        // nothing in it moves with the summer or the wind.
        if (!growing && !r->astir && stage->calm > t) {
            still = stage->calm < r->until ? stage->calm : r->until;
            still = still > t ? still : t;
        }
    } else {
        // And from the end of its life on.
        still = 1e9f;
    }
    if (growing) {
        ends = course(plan, t, stage);
    } else if (stage->blend > 0) {
        // The next plant as it is when it is sown, which has no roots yet:
        // as much of it as there is no longer of this one's sheet.
        *sown = (struct stage){.blend = t < ends ? -stage->blend : 0};
        go_over(r, next, sown, 0, 0, plot, arg);
    }
    laid.again = true;
    return (struct roots_life){plan->last, ends, still};
}

struct roots_life roots_draw(uint32_t seed, uint32_t generation, float t, roots_plot_fn plot,
                             void *arg) {
    // Kept off the stack, like the record of where the roots are.
    static struct roots r;
    static struct plan plans[2];
    static struct stage stages[2];
    return render(&r, plans, stages, seed, generation, t, plot, arg);
}
