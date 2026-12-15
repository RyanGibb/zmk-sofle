/*
 *
 * Copyright (c) 2025 The ZMK Contributors
 * SPDX-License-Identifier: MIT
 *
 */

#include <zephyr/kernel.h>

#include <zephyr/logging/log.h>
LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

#include <zmk/battery.h>
#include <zmk/display.h>
#include "status.h"
#include <zmk/events/usb_conn_state_changed.h>
#include <zmk/event_manager.h>
#include <zmk/events/battery_state_changed.h>
#include <zmk/events/ble_active_profile_changed.h>
#include <zmk/events/endpoint_changed.h>
#include <zmk/events/layer_state_changed.h>
#include <zmk/events/hid_indicators_changed.h>
#include <zmk/hid_indicators.h>
#include <zmk/usb.h>
#include <zmk/ble.h>
#include <zmk/endpoints.h>
#include <zmk/keymap.h>

static sys_slist_t widgets = SYS_SLIST_STATIC_INIT(&widgets);

struct output_status_state {
    struct zmk_endpoint_instance selected_endpoint;
    int active_profile_index;
    bool active_profile_connected;
    bool active_profile_bonded;
    bool profiles_connected[STATUS_PROFILE_COUNT];
    bool profiles_bonded[STATUS_PROFILE_COUNT];
};

struct layer_status_state {
    zmk_keymap_layer_index_t index;
    const char *label;
};

struct caps_status_state {
    bool caps_lock;
};

// Caps Lock bit of the HID LED report.
#define CAPS_LOCK_INDICATOR BIT(1)

static void draw_top(struct zmk_widget_status *widget) {
    const struct status_state *state = &widget->state;
    lv_obj_t *canvas = band_begin(widget->scratch, widget->top);

    lv_draw_label_dsc_t label_dsc;
    init_label_dsc(&label_dsc, LVGL_FOREGROUND, &lv_font_montserrat_16, LV_TEXT_ALIGN_RIGHT);
    lv_draw_rect_dsc_t rect_white_dsc;
    init_rect_dsc(&rect_white_dsc, LVGL_FOREGROUND);

    // Draw battery
    draw_battery(canvas, state);

    // Draw output status
    char output_text[10] = {};

    switch (state->selected_endpoint.transport) {
    case ZMK_TRANSPORT_USB:
        strcat(output_text, LV_SYMBOL_USB);
        break;
    case ZMK_TRANSPORT_BLE:
        if (state->active_profile_bonded) {
            if (state->active_profile_connected) {
                draw_bluetooth(canvas);
            } else {
                strcat(output_text, LV_SYMBOL_CLOSE);
            }
        } else {
            strcat(output_text, LV_SYMBOL_SETTINGS);
        }
        break;
    case ZMK_TRANSPORT_NONE:
        strcat(output_text, LV_SYMBOL_CLOSE);
        break;
    }

    canvas_draw_text(canvas, 0, 0, SCREEN_WIDTH, &label_dsc, output_text);

    // Draw Caps Lock marker
    if (state->caps_lock) {
        lv_draw_label_dsc_t label_dsc_caps;
        init_label_dsc(&label_dsc_caps, LVGL_BACKGROUND, &lv_font_montserrat_18,
                       LV_TEXT_ALIGN_CENTER);
        canvas_draw_rect(canvas, 0, 22, 68, 26, &rect_white_dsc);
        canvas_draw_text(canvas, 0, 25, 68, &label_dsc_caps, "CAPS");
    }

    band_end(widget->scratch, widget->top);
}

// A numbered square for each Bluetooth profile, laid out like the digits on the
// Num layer (and the BT keys on Sys), with the tenth profile as 0, on the left
// as on Num:
//
//   7 8 9
//   4 5 6
//   1 2 3
//   0
//
// The square is solid when that profile is connected and dashed when it is
// paired but not connected; the active profile's number is shown in a filled
// square.
//
// Draws a 20-pixel square around (x, y): its outline, solid or in 2-pixel
// dashes, or the whole square filled.
static void draw_square(lv_obj_t *canvas, int x, int y, bool dashed, bool filled) {
    for (int dy = -10; dy <= 9; dy++) {
        for (int dx = -10; dx <= 9; dx++) {
            const bool side = dx == -10 || dx == 9;
            const bool edge = side || dy == -10 || dy == 9;
            const int along = side ? dy + 10 : dx + 10;
            if (filled || (edge && (!dashed || along % 4 < 2))) {
                lv_canvas_set_px(canvas, x + dx, y + dy, LVGL_FOREGROUND, LV_OPA_COVER);
            }
        }
    }
}

static void draw_middle(struct zmk_widget_status *widget) {
    const struct status_state *state = &widget->state;
    lv_obj_t *canvas = band_begin(widget->scratch, widget->middle);

    // At 18 points Montserrat's digits come out even on the one-bit screen, the
    // 0 included, which at smaller sizes comes out lopsided.
    lv_draw_label_dsc_t label_dsc;
    init_label_dsc(&label_dsc, LVGL_FOREGROUND, &lv_font_montserrat_18, LV_TEXT_ALIGN_CENTER);
    lv_draw_label_dsc_t label_dsc_black;
    init_label_dsc(&label_dsc_black, LVGL_BACKGROUND, &lv_font_montserrat_18, LV_TEXT_ALIGN_CENTER);

    // Draw squares
    for (int i = 0; i < STATUS_PROFILE_COUNT; i++) {
        const int digit = (i + 1) % 10;
        const int row = digit == 0 ? 3 : 2 - (digit - 1) / 3;
        const int col = digit == 0 ? 0 : (digit - 1) % 3;
        const int x = 12 + col * 22;
        const int y = 13 + row * 22;
        const bool selected = i == state->active_profile_index;

        if (selected) {
            draw_square(canvas, x, y, false, true);
        } else if (state->profiles_connected[i]) {
            draw_square(canvas, x, y, false, false);
        } else if (state->profiles_bonded[i]) {
            draw_square(canvas, x, y, true, false);
        }

        char label[12];
        snprintf(label, sizeof(label), "%d", digit);
        canvas_draw_text(canvas, x - 10, y - 11, 20,
                            (selected ? &label_dsc_black : &label_dsc), label);
    }

    band_end(widget->scratch, widget->middle);
}

static void draw_bottom(struct zmk_widget_status *widget) {
    const struct status_state *state = &widget->state;
    lv_obj_t *canvas = band_begin(widget->scratch, widget->bottom);

    lv_draw_label_dsc_t label_dsc;
    init_label_dsc(&label_dsc, LVGL_FOREGROUND, &lv_font_montserrat_14, LV_TEXT_ALIGN_CENTER);

    // Draw layer
    if (state->layer_label == NULL || strlen(state->layer_label) == 0) {
        char text[10] = {};

        sprintf(text, "LAYER %i", state->layer_index);

        canvas_draw_text(canvas, 0, 0, 68, &label_dsc, text);
    } else {
        canvas_draw_text(canvas, 0, 0, 68, &label_dsc, state->layer_label);
    }

    band_end(widget->scratch, widget->bottom);
}

static void set_battery_status(struct zmk_widget_status *widget,
                               struct battery_status_state state) {
#if IS_ENABLED(CONFIG_USB_DEVICE_STACK)
    widget->state.charging = state.usb_present;
#endif /* IS_ENABLED(CONFIG_USB_DEVICE_STACK) */

    widget->state.battery = state.level;

    draw_top(widget);
}

static void battery_status_update_cb(struct battery_status_state state) {
    struct zmk_widget_status *widget;
    SYS_SLIST_FOR_EACH_CONTAINER(&widgets, widget, node) { set_battery_status(widget, state); }
}

static struct battery_status_state battery_status_get_state(const zmk_event_t *eh) {
    const struct zmk_battery_state_changed *ev = as_zmk_battery_state_changed(eh);

    return (struct battery_status_state){
        .level = (ev != NULL) ? ev->state_of_charge : zmk_battery_state_of_charge(),
#if IS_ENABLED(CONFIG_USB_DEVICE_STACK)
        .usb_present = zmk_usb_is_powered(),
#endif /* IS_ENABLED(CONFIG_USB_DEVICE_STACK) */
    };
}

ZMK_DISPLAY_WIDGET_LISTENER(widget_battery_status, struct battery_status_state,
                            battery_status_update_cb, battery_status_get_state)

ZMK_SUBSCRIPTION(widget_battery_status, zmk_battery_state_changed);
#if IS_ENABLED(CONFIG_USB_DEVICE_STACK)
ZMK_SUBSCRIPTION(widget_battery_status, zmk_usb_conn_state_changed);
#endif /* IS_ENABLED(CONFIG_USB_DEVICE_STACK) */

static void set_output_status(struct zmk_widget_status *widget,
                              const struct output_status_state *state) {
    widget->state.selected_endpoint = state->selected_endpoint;
    widget->state.active_profile_index = state->active_profile_index;
    widget->state.active_profile_connected = state->active_profile_connected;
    widget->state.active_profile_bonded = state->active_profile_bonded;
    for (int i = 0; i < STATUS_PROFILE_COUNT; ++i) {
        widget->state.profiles_connected[i] = state->profiles_connected[i];
        widget->state.profiles_bonded[i] = state->profiles_bonded[i];
    }

    draw_top(widget);
    draw_middle(widget);
}

static void output_status_update_cb(struct output_status_state state) {
    struct zmk_widget_status *widget;
    SYS_SLIST_FOR_EACH_CONTAINER(&widgets, widget, node) { set_output_status(widget, &state); }
}

static struct output_status_state output_status_get_state(const zmk_event_t *_eh) {
    struct output_status_state state = {
        .selected_endpoint = zmk_endpoint_get_selected(),
        .active_profile_index = zmk_ble_active_profile_index(),
        .active_profile_connected = zmk_ble_active_profile_is_connected(),
        .active_profile_bonded = !zmk_ble_active_profile_is_open(),
    };
    for (int i = 0; i < STATUS_PROFILE_COUNT; ++i) {
        state.profiles_connected[i] = zmk_ble_profile_is_connected(i);
        state.profiles_bonded[i] = !zmk_ble_profile_is_open(i);
    }
    return state;
}

ZMK_DISPLAY_WIDGET_LISTENER(widget_output_status, struct output_status_state,
                            output_status_update_cb, output_status_get_state)
ZMK_SUBSCRIPTION(widget_output_status, zmk_endpoint_changed);

#if IS_ENABLED(CONFIG_USB_DEVICE_STACK)
ZMK_SUBSCRIPTION(widget_output_status, zmk_usb_conn_state_changed);
#endif
#if defined(CONFIG_ZMK_BLE)
ZMK_SUBSCRIPTION(widget_output_status, zmk_ble_active_profile_changed);
#endif

static void set_layer_status(struct zmk_widget_status *widget, struct layer_status_state state) {
    widget->state.layer_index = state.index;
    widget->state.layer_label = state.label;

    draw_bottom(widget);
}

static void layer_status_update_cb(struct layer_status_state state) {
    struct zmk_widget_status *widget;
    SYS_SLIST_FOR_EACH_CONTAINER(&widgets, widget, node) { set_layer_status(widget, state); }
}

static struct layer_status_state layer_status_get_state(const zmk_event_t *eh) {
    zmk_keymap_layer_index_t index = zmk_keymap_highest_layer_active();
    return (struct layer_status_state){
        .index = index, .label = zmk_keymap_layer_name(zmk_keymap_layer_index_to_id(index))};
}

ZMK_DISPLAY_WIDGET_LISTENER(widget_layer_status, struct layer_status_state, layer_status_update_cb,
                            layer_status_get_state)

ZMK_SUBSCRIPTION(widget_layer_status, zmk_layer_state_changed);

static void set_caps_status(struct zmk_widget_status *widget, struct caps_status_state state) {
    widget->state.caps_lock = state.caps_lock;

    draw_top(widget);
}

static void caps_status_update_cb(struct caps_status_state state) {
    struct zmk_widget_status *widget;
    SYS_SLIST_FOR_EACH_CONTAINER(&widgets, widget, node) { set_caps_status(widget, state); }
}

static struct caps_status_state caps_status_get_state(const zmk_event_t *eh) {
    return (struct caps_status_state){
        .caps_lock = zmk_hid_indicators_get_current_profile() & CAPS_LOCK_INDICATOR};
}

ZMK_DISPLAY_WIDGET_LISTENER(widget_caps_status, struct caps_status_state, caps_status_update_cb,
                            caps_status_get_state)
ZMK_SUBSCRIPTION(widget_caps_status, zmk_hid_indicators_changed);

int zmk_widget_status_init(struct zmk_widget_status *widget, lv_obj_t *parent) {
    // The bands' contents sit 6 pixels apart: the status strip, the Caps Lock
    // marker, the profile squares and the layer name.
    widget->obj = lv_obj_create(parent);
    lv_obj_set_size(widget->obj, SCREEN_HEIGHT, SCREEN_WIDTH);
    widget->top = band_create(widget->obj, widget->top_buf, 0, TOP_HEIGHT);
    widget->middle = band_create(widget->obj, widget->middle_buf, TOP_HEIGHT, MIDDLE_HEIGHT);
    widget->bottom = band_create(widget->obj, widget->bottom_buf, TOP_HEIGHT + MIDDLE_HEIGHT,
                                 BOTTOM_HEIGHT);
    widget->scratch = scratch_create(widget->obj, widget->scratch_buf, MIDDLE_HEIGHT);

    sys_slist_append(&widgets, &widget->node);
    widget_battery_status_init();
    widget_output_status_init();
    widget_layer_status_init();
    widget_caps_status_init();

    return 0;
}

lv_obj_t *zmk_widget_status_obj(struct zmk_widget_status *widget) { return widget->obj; }
