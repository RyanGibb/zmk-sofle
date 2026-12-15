/*
 *
 * Copyright (c) 2025 The ZMK Contributors
 * SPDX-License-Identifier: MIT
 *
 */

#include <lvgl.h>
#include <zmk/endpoints.h>

// The panel is 160 by 68 pixels and is mounted on its side, so the screen
// reads 68 across and 160 down, and its top is the right of the panel. The
// screen is drawn in bands across it. Each band is drawn upright on a scratch
// canvas and then turned a quarter turn onto its own canvas on the panel,
// which is as tall as the band.
#define SCREEN_WIDTH 68
#define SCREEN_HEIGHT 160
#define CANVAS_COLOR_FORMAT LV_COLOR_FORMAT_L8 // a byte a pixel, which LVGL can draw into
// A band's canvas on the panel: the band's height across, the screen's width down.
#define BAND_BUF_SIZE(height)                                                                      \
    LV_CANVAS_BUF_SIZE(height, SCREEN_WIDTH, LV_COLOR_FORMAT_GET_BPP(CANVAS_COLOR_FORMAT),         \
                       LV_DRAW_BUF_STRIDE_ALIGN)
// A scratch canvas for drawing bands up to `height` tall, upright.
#define SCRATCH_BUF_SIZE(height)                                                                   \
    LV_CANVAS_BUF_SIZE(SCREEN_WIDTH, height, LV_COLOR_FORMAT_GET_BPP(CANVAS_COLOR_FORMAT),         \
                       LV_DRAW_BUF_STRIDE_ALIGN)

#if !IS_ENABLED(CONFIG_ZMK_SPLIT) || IS_ENABLED(CONFIG_ZMK_SPLIT_ROLE_CENTRAL)
#include <zephyr/sys/util.h>
#include <zmk/ble.h>

// Bluetooth profiles shown on the status screen, at most one per digit 0-9.
#define STATUS_PROFILE_COUNT MIN(ZMK_BLE_PROFILE_COUNT, 10)
#endif

#define LVGL_BACKGROUND                                                                            \
    IS_ENABLED(CONFIG_NICE_VIEW_WIDGET_INVERTED) ? lv_color_black() : lv_color_white()
#define LVGL_FOREGROUND                                                                            \
    IS_ENABLED(CONFIG_NICE_VIEW_WIDGET_INVERTED) ? lv_color_white() : lv_color_black()

struct status_state {
    uint8_t battery;
    bool charging;
#if !IS_ENABLED(CONFIG_ZMK_SPLIT) || IS_ENABLED(CONFIG_ZMK_SPLIT_ROLE_CENTRAL)
    struct zmk_endpoint_instance selected_endpoint;
    int active_profile_index;
    bool active_profile_connected;
    bool active_profile_bonded;
    bool profiles_connected[STATUS_PROFILE_COUNT];
    bool profiles_bonded[STATUS_PROFILE_COUNT];
    uint8_t layer_index;
    const char *layer_label;
    bool caps_lock;
#else
    bool connected;
#endif
};

struct battery_status_state {
    uint8_t level;
#if IS_ENABLED(CONFIG_USB_DEVICE_STACK)
    bool usb_present;
#endif
};

lv_obj_t *band_create(lv_obj_t *parent, uint8_t *buf, int top, int height);
lv_obj_t *scratch_create(lv_obj_t *parent, uint8_t *buf, int height);
lv_obj_t *band_begin(lv_obj_t *scratch, lv_obj_t *band);
void band_end(lv_obj_t *scratch, lv_obj_t *band);
void draw_battery(lv_obj_t *canvas, const struct status_state *state);
void draw_bluetooth(lv_obj_t *canvas);
void init_label_dsc(lv_draw_label_dsc_t *label_dsc, lv_color_t color, const lv_font_t *font,
                    lv_text_align_t align);
void init_rect_dsc(lv_draw_rect_dsc_t *rect_dsc, lv_color_t bg_color);
void init_line_dsc(lv_draw_line_dsc_t *line_dsc, lv_color_t color, uint8_t width);

void canvas_draw_rect(lv_obj_t *canvas, lv_coord_t x, lv_coord_t y, lv_coord_t w, lv_coord_t h,
                      lv_draw_rect_dsc_t *draw_dsc);
void canvas_draw_text(lv_obj_t *canvas, lv_coord_t x, lv_coord_t y, lv_coord_t max_w,
                      lv_draw_label_dsc_t *draw_dsc, const char *txt);
void canvas_draw_img(lv_obj_t *canvas, lv_coord_t x, lv_coord_t y, const lv_image_dsc_t *src,
                     lv_draw_image_dsc_t *draw_dsc);
