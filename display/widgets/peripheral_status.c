/*
 *
 * Copyright (c) 2023 The ZMK Contributors
 * SPDX-License-Identifier: MIT
 *
 */

#include <zephyr/kernel.h>
#include <zephyr/random/random.h>

#include <zephyr/logging/log.h>
LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

#include <zmk/battery.h>
#include <zmk/display.h>
#include <zmk/events/usb_conn_state_changed.h>
#include <zmk/event_manager.h>
#include <zmk/events/battery_state_changed.h>
#include <zmk/split/bluetooth/peripheral.h>
#include <zmk/events/split_peripheral_status_changed.h>
#include <zmk/usb.h>
#include <zmk/ble.h>

#include "peripheral_status.h"
#include "roots.h"

static sys_slist_t widgets = SYS_SLIST_STATIC_INIT(&widgets);

// Below the status strip, in place of the stock balloon and mountain: a plate
// from a root atlas, on which a plant grows, roots and all, over
// CONFIG_EYELASH_ROOTS_GROW_SECONDS. Every start, including waking from deep
// sleep, sows a new plant on new soil, and so does the &replant behavior.
// Every redraw is the whole plate drawn afresh at the plant's age. The buffer
// lives here, not in the widget, because the screen allocates the widget with
// the central half's struct.
#define ROOTS_GROW_MS (CONFIG_EYELASH_ROOTS_GROW_SECONDS * 1000)
// Redraw about 240 times while it grows, but not more often than every 100 ms
// nor less often than every 15 s.
#define ROOTS_FRAME_MS CLAMP(ROOTS_GROW_MS / 240, 100, 15000)

static uint32_t roots_seed;
static int64_t roots_sown_ms; // the uptime when it was sown
static float roots_end;       // when it is full grown, in its own time
static lv_obj_t *roots_canvas;
static lv_timer_t *roots_timer; // while it is growing
static lv_color_t roots_buf[ROOTS_WIDTH * ROOTS_HEIGHT];

static void roots_plot(void *arg, int x, int y) {
    // The screen is mounted on its side: the top of the picture is the right
    // of the panel.
    roots_buf[x * ROOTS_HEIGHT + (ROOTS_HEIGHT - 1 - y)] = LVGL_FOREGROUND;
}

// Clears the plate and draws the plant at its present age. Returns whether it
// is full grown.
static bool roots_show(void) {
    for (int i = 0; i < ROOTS_WIDTH * ROOTS_HEIGHT; i++) {
        roots_buf[i] = LVGL_BACKGROUND;
    }
    const int64_t age_ms = k_uptime_get() - roots_sown_ms;
    const bool grown = age_ms >= ROOTS_GROW_MS;
    roots_draw(roots_seed, grown ? roots_end : roots_end * age_ms / ROOTS_GROW_MS, roots_plot,
               NULL);
    lv_obj_invalidate(roots_canvas);
    return grown;
}

static void roots_grow(lv_timer_t *timer) {
    if (roots_show()) {
        lv_timer_del(timer);
        roots_timer = NULL;
    }
}

// Sows a new plant on new soil and starts it growing.
static void roots_sow(void) {
    roots_seed = sys_rand32_get();
    roots_sown_ms = k_uptime_get();
    roots_end = roots_draw(roots_seed, -1, roots_plot, NULL);
    if (!roots_show() && roots_timer == NULL) {
        roots_timer = lv_timer_create(roots_grow, ROOTS_FRAME_MS, NULL);
    }
}

static void roots_replant_work_cb(struct k_work *work) {
    if (roots_canvas != NULL) {
        roots_sow();
    }
}

static K_WORK_DEFINE(roots_replant_work, roots_replant_work_cb);

// Called by the &replant behavior, which can run on any thread, so the
// sowing is left to the display's work queue, where LVGL is driven.
void eyelash_roots_replant(void) {
    k_work_submit_to_queue(zmk_display_work_q(), &roots_replant_work);
}

static void roots_init(lv_obj_t *parent) {
    roots_canvas = lv_canvas_create(parent);
    lv_obj_align(roots_canvas, LV_ALIGN_TOP_LEFT, 0, 0);
    lv_canvas_set_buffer(roots_canvas, roots_buf, ROOTS_HEIGHT, ROOTS_WIDTH,
                         LV_IMG_CF_TRUE_COLOR);
    roots_sow();
}

struct peripheral_status_state {
    bool connected;
};

static void draw_top(lv_obj_t *widget, lv_color_t cbuf[], const struct status_state *state) {
    lv_obj_t *canvas = lv_obj_get_child(widget, 0);

    lv_draw_label_dsc_t label_dsc;
    init_label_dsc(&label_dsc, LVGL_FOREGROUND, &lv_font_montserrat_16, LV_TEXT_ALIGN_RIGHT);
    lv_draw_rect_dsc_t rect_black_dsc;
    init_rect_dsc(&rect_black_dsc, LVGL_BACKGROUND);

    // Fill background
    lv_canvas_draw_rect(canvas, 0, 0, CANVAS_SIZE, CANVAS_SIZE, &rect_black_dsc);

    // Draw battery
    draw_battery(canvas, state);

    // Draw output status
    if (state->connected) {
        draw_bluetooth(canvas);
    } else {
        lv_canvas_draw_text(canvas, 0, 0, CANVAS_SIZE, &label_dsc, LV_SYMBOL_CLOSE);
    }

    // Rotate canvas
    rotate_canvas(canvas, cbuf);
}

static void set_battery_status(struct zmk_widget_status *widget,
                               struct battery_status_state state) {
#if IS_ENABLED(CONFIG_USB_DEVICE_STACK)
    widget->state.charging = state.usb_present;
#endif /* IS_ENABLED(CONFIG_USB_DEVICE_STACK) */

    widget->state.battery = state.level;

    draw_top(widget->obj, widget->cbuf, &widget->state);
}

static void battery_status_update_cb(struct battery_status_state state) {
    struct zmk_widget_status *widget;
    SYS_SLIST_FOR_EACH_CONTAINER(&widgets, widget, node) { set_battery_status(widget, state); }
}

static struct battery_status_state battery_status_get_state(const zmk_event_t *eh) {
    return (struct battery_status_state){
        .level = zmk_battery_state_of_charge(),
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

static struct peripheral_status_state get_state(const zmk_event_t *_eh) {
    return (struct peripheral_status_state){.connected = zmk_split_bt_peripheral_is_connected()};
}

static void set_connection_status(struct zmk_widget_status *widget,
                                  struct peripheral_status_state state) {
    widget->state.connected = state.connected;

    draw_top(widget->obj, widget->cbuf, &widget->state);
}

static void output_status_update_cb(struct peripheral_status_state state) {
    struct zmk_widget_status *widget;
    SYS_SLIST_FOR_EACH_CONTAINER(&widgets, widget, node) { set_connection_status(widget, state); }
}

ZMK_DISPLAY_WIDGET_LISTENER(widget_peripheral_status, struct peripheral_status_state,
                            output_status_update_cb, get_state)
ZMK_SUBSCRIPTION(widget_peripheral_status, zmk_split_peripheral_status_changed);

int zmk_widget_status_init(struct zmk_widget_status *widget, lv_obj_t *parent) {
    widget->obj = lv_obj_create(parent);
    lv_obj_set_size(widget->obj, 160, 68);
    lv_obj_t *top = lv_canvas_create(widget->obj);
    lv_obj_align(top, LV_ALIGN_TOP_RIGHT, 0, 0);
    lv_canvas_set_buffer(top, widget->cbuf, CANVAS_SIZE, CANVAS_SIZE, LV_IMG_CF_TRUE_COLOR);

    roots_init(widget->obj);

    sys_slist_append(&widgets, &widget->node);
    widget_battery_status_init();
    widget_peripheral_status_init();

    return 0;
}

lv_obj_t *zmk_widget_status_obj(struct zmk_widget_status *widget) { return widget->obj; }
