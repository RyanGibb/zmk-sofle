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

// The peripheral half's screen: the status strip, and the root-atlas plate
// below it.
#define STRIP_HEIGHT 20

struct zmk_widget_status {
    sys_snode_t node;
    lv_obj_t *obj;
    lv_obj_t *strip, *scratch;
    uint8_t strip_buf[BAND_BUF_SIZE(STRIP_HEIGHT)];
    uint8_t scratch_buf[SCRATCH_BUF_SIZE(STRIP_HEIGHT)];
    struct status_state state;
};

int zmk_widget_status_init(struct zmk_widget_status *widget, lv_obj_t *parent);
lv_obj_t *zmk_widget_status_obj(struct zmk_widget_status *widget);
