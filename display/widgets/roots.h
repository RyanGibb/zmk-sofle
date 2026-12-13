/*
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <stdint.h>

// A plant and its roots, drawn like the sheets of a root atlas: a soil line
// with ruler ticks, a depth axis with ticks and the soil horizons marked on
// it, and a plant of one of sixteen kinds:
//
// - taprooted herbs and a tree: a bush bean, which grows from a sprout to
//   bearing pods, with nodules on its roots, an oak seedling from its acorn,
//   a sunflower, and a dandelion with its clock;
// - plants with storage organs: a carrot, a potato with tubers on stolons,
//   and a bulb with a beard of roots;
// - grasses: a grass with a tuft of fine roots, a creeping grass spreading by
//   a rhizome, and maize with prop roots;
// - low and odd plants: a rosette with wide, shallow roots, a fern whose
//   fronds unroll, and a cactus with roots spreading just under the surface;
// - water plants: a water lily in a pond and a mangrove on stilt roots, both
//   rooted in the mud under the water;
// - a fungus: mushrooms on a web of threads through the topsoil.
//
// Plants of a kind differ too, in how deep, how wavy and how branched their
// roots are. So does the soil: the A horizon is thin on some sheets and deep
// on others, and one sheet in three has a B horizon under it. Roots thin
// out, straighten and branch less in the lower horizons.
//
// The plant grows with time. Roots and stems lengthen at their tips and
// thicken with age, leaves open and enlarge, fronds unroll, and tubers,
// pods, storage roots and flower heads swell, so that at any time the
// picture is of a younger plant, not of part of the finished one.
//
// The picture is portrait, ROOTS_WIDTH across and ROOTS_HEIGHT down, and is
// the same for the same seed and time.

#define ROOTS_WIDTH 68
#define ROOTS_HEIGHT 140

typedef void (*roots_plot_fn)(void *arg, int x, int y);

// Plots the whole picture as it is at time t, on a canvas that the caller
// has cleared, and returns the time at which the plant is full grown, which
// differs from plant to plant but not with t. At time 0 the picture is the
// sheet and what is planted in it (a seed, acorn, bulb or seed potato) or lies
// on it (water), and before then nothing; from the returned time on it does
// not change.
//
// It keeps some working state of its own, so it must not be called from two
// threads at once.
float roots_draw(uint32_t seed, float t, roots_plot_fn plot, void *arg);
