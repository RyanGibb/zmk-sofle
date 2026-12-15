/*
 *
 * Copyright (c) 2023 The ZMK Contributors
 * SPDX-License-Identifier: MIT
 *
 */

#pragma once

#include <lvgl.h>
#include <zephyr/kernel.h>
#include "util.h"

// The bands of the central half's screen, from the top: the status strip and
// the Caps Lock marker, the profile squares, and the layer name.
#define TOP_HEIGHT 51
#define MIDDLE_HEIGHT 92
#define BOTTOM_HEIGHT (SCREEN_HEIGHT - TOP_HEIGHT - MIDDLE_HEIGHT)

struct zmk_widget_status {
    sys_snode_t node;
    lv_obj_t *obj;
    lv_obj_t *top, *middle, *bottom, *scratch;
    uint8_t top_buf[BAND_BUF_SIZE(TOP_HEIGHT)];
    uint8_t middle_buf[BAND_BUF_SIZE(MIDDLE_HEIGHT)];
    uint8_t bottom_buf[BAND_BUF_SIZE(BOTTOM_HEIGHT)];
    uint8_t scratch_buf[SCRATCH_BUF_SIZE(MIDDLE_HEIGHT)];
    struct status_state state;
};

int zmk_widget_status_init(struct zmk_widget_status *widget, lv_obj_t *parent);
lv_obj_t *zmk_widget_status_obj(struct zmk_widget_status *widget);
