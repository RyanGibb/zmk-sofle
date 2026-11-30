/*
 *
 * Copyright (c) 2023 The ZMK Contributors
 * SPDX-License-Identifier: MIT
 *
 */

#include <stdio.h>
#include <zephyr/kernel.h>
#include "util.h"

LV_IMG_DECLARE(bolt);

void rotate_canvas(lv_obj_t *canvas, lv_color_t cbuf[]) {
    static lv_color_t cbuf_tmp[CANVAS_SIZE * CANVAS_SIZE];
    memcpy(cbuf_tmp, cbuf, sizeof(cbuf_tmp));
    lv_img_dsc_t img;
    img.data = (void *)cbuf_tmp;
    img.header.cf = LV_IMG_CF_TRUE_COLOR;
    img.header.w = CANVAS_SIZE;
    img.header.h = CANVAS_SIZE;

    lv_canvas_fill_bg(canvas, LVGL_BACKGROUND, LV_OPA_COVER);
    lv_canvas_transform(canvas, &img, 900, LV_IMG_ZOOM_NONE, -1, 0, CANVAS_SIZE / 2,
                        CANVAS_SIZE / 2, true);
}

void draw_battery(lv_obj_t *canvas, const struct status_state *state) {
    lv_draw_rect_dsc_t rect_black_dsc;
    init_rect_dsc(&rect_black_dsc, LVGL_BACKGROUND);
    lv_draw_rect_dsc_t rect_white_dsc;
    init_rect_dsc(&rect_white_dsc, LVGL_FOREGROUND);

    lv_canvas_draw_rect(canvas, 0, 2, 29, 12, &rect_white_dsc);
    lv_canvas_draw_rect(canvas, 1, 3, 27, 10, &rect_black_dsc);

    // The percentage goes inside the outline in place of the stock fill bar.
    lv_draw_label_dsc_t label_dsc;
    init_label_dsc(&label_dsc, LVGL_FOREGROUND, &lv_font_unscii_8, LV_TEXT_ALIGN_CENTER);
    char text[5] = {};
    snprintf(text, sizeof(text), state->battery < 100 ? "%d%%" : "%d", MIN(state->battery, 100));
    lv_canvas_draw_text(canvas, 1, 4, 27, &label_dsc, text);

    lv_canvas_draw_rect(canvas, 30, 5, 3, 6, &rect_white_dsc);
    lv_canvas_draw_rect(canvas, 31, 6, 1, 4, &rect_black_dsc);

    if (state->charging) {
        lv_draw_img_dsc_t img_dsc;
        lv_draw_img_dsc_init(&img_dsc);
        lv_canvas_draw_img(canvas, 35, -1, &bolt, &img_dsc);
    }
}

// A bare Bluetooth rune in the top-right corner, filling the height of the
// status strip. The font's own Bluetooth symbol is smaller and sits in an
// oval, and lines drawn at this size come out lumpy, so it is a fixed bitmap:
// one row per entry, most significant of the 12 bits on the left.
#define BLUETOOTH_WIDTH 12

static const uint16_t bluetooth_rows[] = {
    0x060, 0x070, 0x078, 0x06c, 0xc66, 0x663, 0x366, 0x1ec, 0x0f8, 0x070,
    0x070, 0x0f8, 0x1ec, 0x366, 0x663, 0xc66, 0x06c, 0x078, 0x070, 0x060,
};

void draw_bluetooth(lv_obj_t *canvas) {
    lv_draw_rect_dsc_t rect_dsc;
    init_rect_dsc(&rect_dsc, LVGL_FOREGROUND);

    const int x0 = CANVAS_SIZE - BLUETOOTH_WIDTH - 1;
    for (int y = 0; y < ARRAY_SIZE(bluetooth_rows); y++) {
        for (int x = 0; x < BLUETOOTH_WIDTH; x++) {
            if (bluetooth_rows[y] & BIT(BLUETOOTH_WIDTH - 1 - x)) {
                lv_canvas_draw_rect(canvas, x0 + x, y, 1, 1, &rect_dsc);
            }
        }
    }
}

void init_label_dsc(lv_draw_label_dsc_t *label_dsc, lv_color_t color, const lv_font_t *font,
                    lv_text_align_t align) {
    lv_draw_label_dsc_init(label_dsc);
    label_dsc->color = color;
    label_dsc->font = font;
    label_dsc->align = align;
}

void init_rect_dsc(lv_draw_rect_dsc_t *rect_dsc, lv_color_t bg_color) {
    lv_draw_rect_dsc_init(rect_dsc);
    rect_dsc->bg_color = bg_color;
}

void init_line_dsc(lv_draw_line_dsc_t *line_dsc, lv_color_t color, uint8_t width) {
    lv_draw_line_dsc_init(line_dsc);
    line_dsc->color = color;
    line_dsc->width = width;
}

void init_arc_dsc(lv_draw_arc_dsc_t *arc_dsc, lv_color_t color, uint8_t width) {
    lv_draw_arc_dsc_init(arc_dsc);
    arc_dsc->color = color;
    arc_dsc->width = width;
}
