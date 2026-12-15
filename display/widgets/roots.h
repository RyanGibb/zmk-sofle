/*
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <stdint.h>

// A plant and its roots, drawn like the sheets of a root atlas: a soil line
// with ruler ticks, a depth axis with ticks and the soil horizons marked on
// it, and a plant of one of twenty-four kinds, numbered in this order:
//
// - a dandelion with its clock, whose taproot forks low down, and has
//   laterals that branch again;
// - ribwort plantain, a rosette with flower spikes and a wide, deep mesh of
//   wiry roots;
// - a sunflower, with a dense fan of roots that meander;
// - a carrot, which is only the top of its root, with long, level laterals;
// - beetroot, sitting on the surface over a wide, twiggy fan of roots;
// - a potato, with tubers clustered under the stem and a wide, bushy mass
//   of roots;
// - an onion, its bulb sitting on the surface over a fan of many long,
//   straight roots;
// - a spring snowflake, its bulb buried deep, with a wide beard of wavy
//   roots, and a sheath from it up to the surface, or a clump of two such
//   bulbs, with room left beside it for those that split off later;
// - an orchid, with two tubers, a full one and last year's, which has
//   shrivelled, that its roots fan out over, and a tall flower spike;
// - ryegrass, with a wide, dense fan of fine roots;
// - couch grass, spreading by a rhizome just under the surface;
// - maize, with leaves that arch over and hang, a wide, shallow fan of
//   roots, and short brace roots;
// - a bush bean, which grows from a sprout to bearing pods, with a bushy mass
//   of roots and nodules on them;
// - a cabbage, whose roots spread far wider than its head, which its outer
//   leaves stand in front of;
// - a creeping thistle, with a deep taproot, runners, and a second shoot
//   coming up from one of them;
// - an oak, which grows from its acorn into a sapling, with a mat of roots
//   under the surface, a deep taproot and a fan at the bottom of it;
// - a young Scots pine, with whorls of level branches, and sinker roots
//   dropping from level ones;
// - heather, drawn large: a low shrub over a wide mat of roots;
// - a water lily in a pond, with three to five pads and maybe a flower;
// - a fern, whose fronds unroll from fiddleheads, over a short rhizome with
//   wiry roots hanging from it;
// - horsetail in a deep pond, its stems rising from a rhizome on the mud
//   near the bottom of the sheet to well above the water;
// - a cactus, over a short taproot and a few long roots that spread wide
//   just under the surface;
// - a mangrove on stilt roots, in water;
// - a fungus: two to four mushrooms on a web of threads, with strands
//   hanging from it.
//
// Over a pond the sheet's line is the water surface, the depth axis starts
// there, and the water has a letter like a horizon: W. The mud under the
// water is a row of dots. Under the horsetail's pond there is only a strip
// of mud, which is all A horizon.
//
// Plants of a kind differ too, in how deep, how wavy and how branched their
// roots are. So does the soil: the A horizon is thin on some sheets and deep
// on others, and one sheet in three has a B horizon under it. Roots thin
// out, straighten and branch less in the lower horizons.
//
// The roots are drawn as the atlas draws them. A root is a line one pixel
// wide, kinked every few pixels, that keeps a pixel clear of every other root
// once it is clear of where it started, so that no two meet and none encloses
// any soil. Laterals leave the main roots, on some plants they branch again,
// and short twigs stand across all of them, to either side by turns. Little is
// thick: the neck of a taproot, a woody core, a rhizome, a storage root, and
// those thicken or grow out with age. A crown, or the foot of a bulb, is dark
// only because its roots crowd together where they leave it: a seedling first
// sends one root down, and the others follow. The sheet is a window on to soil
// that goes on past it: a root that reaches its right-hand edge or its bottom
// edge, or the depth axis on the left, is cut off there.
//
// The plant grows with time. Roots lengthen at their tips, keeping pace with
// the shoot, and put out their laterals and twigs behind them; stems
// lengthen and thicken with age, leaves open and enlarge, fronds unroll, and
// tubers, pods, storage roots and flower heads swell, so that at any time the
// picture is of a younger plant, not of part of the finished one.
//
// When it is full grown the plant lives out its life, as its kind does. The
// sunflower, potato, maize and bean live one year: they stand full grown for
// a while, shed a seed, and die. The carrot, beetroot, onion and cabbage live
// two: the leaves die back in the first winter, and in the second year they
// regrow, and a flowering stalk comes up, as tall as the sheet has room for;
// the carrot's, the beetroot's and the cabbage's leaves are then not much
// more than half as long, so that it stands well over them. The other herbs,
// the water plants and the fern live three years, and each winter the shoot
// dies back to the root, bulb, tubers or rhizome, which stay. The shoot that
// regrows is not the same one again: the plant has the build and the roots
// that it had, but its leaves and stems each differ a little, every year.
// Some are bigger every year as well: the dandelion and the ribwort have two
// more leaves, the ryegrass two more blades, the fern one more frond, and
// the water lily two more pads, to either side of those that it has, where
// the sheet has room for them, and a longer rhizome with roots along the
// new part. The horsetail's rhizome creeps on as the couch grass's does, and
// new stems come up from it; a third shoot comes up from the creeping
// thistle's runner. And the roots of all these but the couch grass and the
// thistle grow on as the trees' do, from the tips of those that they had.
// One or two smaller bulbs split off from the snowflake's, in its second
// spring and its third, beside it and level with it, each with a few roots,
// a sheath and a leaf of its own, and a flower from its second spring.
// The orchid's old tuber shrivels as its new one swells, and is gone by the
// winter. The fungus's mushrooms rot away and others come up, twice, a
// little way along from where the last were, and not always as many, while
// its web stays. The oak is a sapling in its first year, and over five
// more grows on into a tree, in the room that the sapling had: its trunk
// thickens, its branches grow on and fork, and its leaves are drawn as one,
// the scalloped outline of a crown, which goes each autumn and comes each
// spring. The pine grows on for six more years: its trunk thickens, its lower
// branches die and drop, and the upper ones grow on. Both trees' roots grow
// on with them: from the tip of a main root another goes on, down from the
// taproot and outwards from the rest, until the sheet cuts it off, and the
// roots at the foot of the trunk thicken, and the pine's sinkers. The
// heather, cactus and
// mangrove stand for a long while, during which the heather comes into
// flower and goes out of it, a flower opens and closes on the top of the
// cactus, and the mangrove drops a seedling from each of its twigs in turn.
// These lives are not to scale with each other: the longest is about three
// times the shortest.
//
// In an autumn the leaves wilt, slowly, come away one after another, drop
// to the ground and crumble there, and the stems sag: a thin one bends over
// until it hangs, and a stem in joints breaks a third of the way up the
// shoot, so that its top falls over, in two pieces or more that fold up if
// the sheet has no room for it in one. A shoot that dies back then
// shrinks to the ground, and regrows in spring faster than it first grew.
// In its last summer the plant sheds a seed from its top, or from a pod or
// a flower head: an acorn from the oak, a small bulb from the onion and the
// snowflake, a small tuber from the potato, and from the fern, the horsetail,
// the orchid and the fungus a spore, which is one pixel. It falls, is blown
// a little, lands and sinks slowly into the ground. A plant with three years
// or more sheds one in each of the others too, and a tree in each but its
// first, which falls wide, sinks in and rots. The dandelion's clock and the
// creeping thistle's heads give theirs to the wind instead: once the plant
// is full grown the seeds leave one or two at a time, each a pixel under a
// tick of down, lifting and drifting off the sheet, until the knob or the
// ball that bore them is bare, and the stalk stands until they have gone;
// in the last year one of them, after the wind has lifted it and carried it
// off, curves back down to where the next plant is sown, loses its down
// when it has landed, and swells into a seed there.
// Other things travel in the same way. The pine sheds winged seeds from its
// branches every summer that it is a tree, which spin down as they drift;
// in its last year one comes down likewise, on its wing.
// The fern's open fronds, the tips of the horsetail's stems and the caps of
// the fungus shed spores, which drift off as specks of dust. The bean's pods
// drop their beans to the ground. And as the sunflower's seeds ripen its
// head nods over, before the seed falls from it. The couch grass spreads:
// in the springs after its first its rhizome creeps on, to the side of the
// sheet if it gets that far, and its new nodes root and send up tillers.
// Then the leaves fall for
// the last time; a dead tree's trunk is left in outline, its branches drop
// and it falls over; what is left above ground sinks and crumbles away,
// pixel by pixel, and the roots rot away likewise, from their tips inwards,
// those that grew on in later years first.
// Then what the next plant is sown as comes, pixel by
// pixel, where the seed came to rest. That plant is the next generation: of
// the same kind, in the same ground, with its soil surface and its water
// where the first plant of the line had them, but otherwise as different
// from its parent as any two plants of a kind, so long as its shoot fits
// above that ground. Nothing appears or vanishes all at once.
//
// The picture is portrait, ROOTS_WIDTH across and ROOTS_HEIGHT down, and is
// the same for the same seed, generation and time.

#define ROOTS_WIDTH 68
#define ROOTS_HEIGHT 140

typedef void (*roots_plot_fn)(void *arg, int x, int y);

// The times of a plant's life, which differ from plant to plant, and how long
// the picture that was drawn lasts.
struct roots_life {
    float prime; // the time at which the plant is full grown
    float ends;  // the time at which its life is over and the next one's begins
    float still; // the time until which the picture stays as it was drawn:
                 // the time that it was drawn for, if it is changing
};

// Plots the whole picture of a plant as it is at time t of its life, on a
// canvas that the caller has cleared, and returns the times of that life,
// which do not depend on t. The seed settles the kind of plant and its soil,
// and the generation which of its line it is, the first being 0: each grows
// from the seed of the one before.
//
// At time 0 the picture is the sheet and what is planted in it (a seed,
// acorn, bulb or seed potato) or lies on it (water), and before then nothing.
// Up to its prime the plant grows, and at its prime it is full grown. From
// the end of its life on, the picture is that of the next generation at time
// 0: to go on, draw that generation, counting its time from this one's end.
//
// It keeps some working state of its own, so it must not be called from two
// threads at once. That includes what it found out about the plant that it
// drew last, and how its roots lay, about 7 KB in all: so a picture of the
// same plant, of the same generation, at another time, takes about a tenth
// as long as its first two do, or as one of another plant does, and is no
// different for it.
//
// The life that it returns also says until when the picture stays as it was
// drawn. There is no need to draw the plant again before then: as it stands
// full grown, if nothing about it moves then, and in the winter.

struct roots_life roots_draw(uint32_t seed, uint32_t generation, float t, roots_plot_fn plot,
                             void *arg);
