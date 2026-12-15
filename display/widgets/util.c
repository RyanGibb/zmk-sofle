/*
 *
 * Copyright (c) 2023 The ZMK Contributors
 * SPDX-License-Identifier: MIT
 *
 */

#include <zephyr/kernel.h>
#include "util.h"

LV_IMG_DECLARE(bolt);

// Makes the canvas for the band of the screen that is `height` pixels tall and
// starts `top` pixels down.
lv_obj_t *band_create(lv_obj_t *parent, uint8_t *buf, int top, int height) {
    lv_obj_t *band = lv_canvas_create(parent);
    lv_canvas_set_buffer(band, buf, height, SCREEN_WIDTH, CANVAS_COLOR_FORMAT);
    lv_obj_align(band, LV_ALIGN_TOP_LEFT, SCREEN_HEIGHT - top - height, 0);
    return band;
}

// Makes a hidden canvas to draw bands up to `height` tall on, upright.
lv_obj_t *scratch_create(lv_obj_t *parent, uint8_t *buf, int height) {
    lv_obj_t *scratch = lv_canvas_create(parent);
    lv_obj_add_flag(scratch, LV_OBJ_FLAG_HIDDEN);
    lv_canvas_set_buffer(scratch, buf, SCREEN_WIDTH, height, CANVAS_COLOR_FORMAT);
    return scratch;
}

// Sizes the scratch canvas to the band and clears it, ready to draw the band
// on, upright. Returns the scratch canvas.
lv_obj_t *band_begin(lv_obj_t *scratch, lv_obj_t *band) {
    const int height = lv_canvas_get_draw_buf(band)->header.w;
    lv_canvas_set_buffer(scratch, lv_canvas_get_draw_buf(scratch)->data, SCREEN_WIDTH, height,
                         CANVAS_COLOR_FORMAT);
    lv_canvas_fill_bg(scratch, LVGL_BACKGROUND, LV_OPA_COVER);
    return scratch;
}

// Turns what was drawn on the scratch canvas a quarter turn onto the band.
void band_end(lv_obj_t *scratch, lv_obj_t *band) {
    const lv_draw_buf_t *src = lv_canvas_get_draw_buf(scratch);
    lv_draw_buf_t *dst = lv_canvas_get_draw_buf(band);
    const int height = dst->header.w;
    for (int y = 0; y < height; y++) {
        const uint8_t *row = src->data + y * src->header.stride;
        for (int x = 0; x < SCREEN_WIDTH; x++) {
            dst->data[x * dst->header.stride + height - 1 - y] = row[x];
        }
    }
    lv_obj_invalidate(band);
}

void draw_battery(lv_obj_t *canvas, const struct status_state *state) {
    lv_draw_rect_dsc_t rect_black_dsc;
    init_rect_dsc(&rect_black_dsc, LVGL_BACKGROUND);
    lv_draw_rect_dsc_t rect_white_dsc;
    init_rect_dsc(&rect_white_dsc, LVGL_FOREGROUND);

    canvas_draw_rect(canvas, 0, 2, 29, 12, &rect_white_dsc);
    canvas_draw_rect(canvas, 1, 3, 27, 10, &rect_black_dsc);
    canvas_draw_rect(canvas, 2, 4, (state->battery + 2) / 4, 8, &rect_white_dsc);
    canvas_draw_rect(canvas, 30, 5, 3, 6, &rect_white_dsc);
    canvas_draw_rect(canvas, 31, 6, 1, 4, &rect_black_dsc);

    if (state->charging) {
        lv_draw_image_dsc_t img_dsc;
        lv_draw_image_dsc_init(&img_dsc);
        canvas_draw_img(canvas, 35, -1, &bolt, &img_dsc);
    }
}

// A bare Bluetooth rune in the top-right corner, as tall as the charging
// bolt. The font's own Bluetooth symbol is smaller and sits in an
// oval, and lines drawn at this size come out lumpy, so it is a fixed bitmap:
// one row per entry, most significant of the 10 bits on the left.
#define BLUETOOTH_WIDTH 10

static const uint16_t bluetooth_rows[] = {
    0x030, 0x038, 0x03c, 0x336, 0x1b3, 0x0f6, 0x07c, 0x038,
    0x038, 0x07c, 0x0f6, 0x1b3, 0x336, 0x03c, 0x038, 0x030,
};

void draw_bluetooth(lv_obj_t *canvas) {
    const int x0 = SCREEN_WIDTH - BLUETOOTH_WIDTH - 1;
    for (int y = 0; y < ARRAY_SIZE(bluetooth_rows); y++) {
        for (int x = 0; x < BLUETOOTH_WIDTH; x++) {
            if (bluetooth_rows[y] & BIT(BLUETOOTH_WIDTH - 1 - x)) {
                lv_canvas_set_px(canvas, x0 + x, y, LVGL_FOREGROUND, LV_OPA_COVER);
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

void canvas_draw_rect(lv_obj_t *canvas, lv_coord_t x, lv_coord_t y, lv_coord_t w, lv_coord_t h,
                      lv_draw_rect_dsc_t *draw_dsc) {
    lv_layer_t layer;
    lv_canvas_init_layer(canvas, &layer);

    lv_area_t coords = {x, y, x + w - 1, y + h - 1};
    lv_draw_rect(&layer, draw_dsc, &coords);

    lv_canvas_finish_layer(canvas, &layer);
}

void canvas_draw_text(lv_obj_t *canvas, lv_coord_t x, lv_coord_t y, lv_coord_t max_w,
                      lv_draw_label_dsc_t *draw_dsc, const char *txt) {
    lv_layer_t layer;
    lv_canvas_init_layer(canvas, &layer);

    draw_dsc->text = txt;
    lv_area_t coords = {x, y, x + max_w - 1, y + SCREEN_HEIGHT};
    lv_draw_label(&layer, draw_dsc, &coords);

    lv_canvas_finish_layer(canvas, &layer);
}

void canvas_draw_img(lv_obj_t *canvas, lv_coord_t x, lv_coord_t y, const lv_image_dsc_t *src,
                     lv_draw_image_dsc_t *draw_dsc) {
    lv_layer_t layer;
    lv_canvas_init_layer(canvas, &layer);

    draw_dsc->src = src;
    lv_area_t coords = {x, y, x + src->header.w - 1, y + src->header.h - 1};
    lv_draw_image(&layer, draw_dsc, &coords);

    lv_canvas_finish_layer(canvas, &layer);
}
