/*
 *
 * Copyright (c) 2023 The ZMK Contributors
 * SPDX-License-Identifier: MIT
 *
 */

#include <zephyr/kernel.h>
#include <zephyr/random/random.h>
#include <zephyr/drivers/display.h>
#include <zephyr/settings/settings.h>
#include <zephyr/sys/atomic.h>
#include <stdio.h>
#include <stdlib.h>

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
#include <zmk/activity.h>
#include <zmk/events/activity_state_changed.h>

#if IS_ENABLED(CONFIG_EYELASH_ROOTS_TIMING) && IS_ENABLED(CONFIG_CDC_ACM_DTE_RATE_CALLBACK_SUPPORT)
#include <zephyr/drivers/uart/cdc_acm.h>
#include <zephyr/sys/reboot.h>
#include <dt-bindings/zmk/reset.h>
#if IS_ENABLED(CONFIG_RETENTION_BOOT_MODE)
#include <zephyr/retention/bootmode.h>
#endif
#endif

#include "peripheral_status.h"
#include "roots.h"

static sys_slist_t widgets = SYS_SLIST_STATIC_INIT(&widgets);

// Below the status strip, in place of the stock balloon and mountain: a plate
// from a root atlas, on which a plant lives its whole life, roots and all. It
// grows, ages, dies and drops a seed, which grows into the next plant of its
// kind, and so on for ever. The plate is redrawn, the whole of it afresh, at
// every frame, and each frame moves the plant on by half a unit of
// roots_draw()'s time. Every start sows a new plant on new soil, and so does
// the &replant behavior, except waking from the deep sleep that comes after a
// while idle: the plant is saved as the half goes to sleep, and goes on from
// there when it wakes. Off or a reset gives a new plant.
//
// The paces, as milliseconds between frames, which &faster and &slower step
// through. The one in use is kept in the settings, or else starts nearest
// CONFIG_EYELASH_ROOTS_FRAME_SECONDS.
static const uint16_t roots_paces[] = {100, 1000, 2000, 5000, 10000, 20000, 60000};
static int roots_pace = -1;
#define ROOTS_FRAME_MS ((int64_t)roots_paces[roots_pace])
#define ROOTS_UNIT_MS (2 * ROOTS_FRAME_MS)
// How long the status strip shows a new pace.
#define ROOTS_PACE_SHOWN_MS 2000

static uint32_t roots_seed;       // the first plant's, which its line keeps
static uint32_t roots_generation; // how many plants came before this one
static int64_t roots_sown_ms;     // the uptime when this one was sown
static lv_obj_t *roots_canvas;
static lv_timer_t *roots_timer;
// The plate is drawn on its side: ROOTS_HEIGHT pixels across, ROOTS_WIDTH down.
#define ROOTS_STRIDE LV_DRAW_BUF_STRIDE(ROOTS_HEIGHT, CANVAS_COLOR_FORMAT)
static uint8_t roots_buf[LV_CANVAS_BUF_SIZE(ROOTS_HEIGHT, ROOTS_WIDTH,
                                           LV_COLOR_FORMAT_GET_BPP(CANVAS_COLOR_FORMAT),
                                           LV_DRAW_BUF_STRIDE_ALIGN)];

static void roots_plot(void *arg, int x, int y) {
    // The screen is mounted on its side: the top of the picture is the right
    // of the panel.
    roots_buf[x * ROOTS_STRIDE + (ROOTS_HEIGHT - 1 - y)] = lv_color_luminance(LVGL_FOREGROUND);
}

// The plate is sent to the screen here, not by LVGL, which would redraw the
// canvas into its own buffer and convert that a pixel at a time on every
// frame. The screen is written a whole line at a time, and its lines run
// across the plate and the status strip beside it, so each line is put
// together from both canvases, and only the lines that differ from what was
// last sent are sent. LVGL still draws the strip, and the whole screen when it
// needs to, from the same canvases, so the two always agree. A line is a row
// of the canvases, and a column of the picture.
static uint8_t roots_lines[SCREEN_WIDTH][SCREEN_HEIGHT / 8]; // as last sent, a bit a pixel

// Sends the lines of the screen that have changed. Returns false, having sent
// nothing, if the canvases are not yet laid out side by side across the
// screen, as they are once LVGL has placed them.
static bool roots_send_changed(void) {
    const struct device *display = DEVICE_DT_GET(DT_CHOSEN(zephyr_display));
    struct zmk_widget_status *widget = SYS_SLIST_PEEK_HEAD_CONTAINER(&widgets, widget, node);
    if (widget == NULL || !device_is_ready(display)) {
        return false;
    }
    lv_area_t plate, strip;
    lv_obj_get_coords(roots_canvas, &plate);
    lv_obj_get_coords(widget->strip, &strip);
    if (plate.x1 != 0 || plate.y1 != 0 || lv_area_get_width(&plate) != ROOTS_HEIGHT ||
        lv_area_get_height(&plate) != ROOTS_WIDTH || strip.x1 != ROOTS_HEIGHT || strip.y1 != 0 ||
        lv_area_get_width(&strip) != STRIP_HEIGHT) {
        return false;
    }
    const lv_draw_buf_t *plate_buf = lv_canvas_get_draw_buf(roots_canvas);
    const lv_draw_buf_t *strip_buf = lv_canvas_get_draw_buf(widget->strip);
    int run = -1; // the first of the changed lines not yet sent
    for (int y = 0; y <= SCREEN_WIDTH; y++) {
        bool changed = false;
        if (y < SCREEN_WIDTH) {
            // Dark pixels are 1 and light 0, the first pixel in the lowest bit.
            uint8_t line[SCREEN_HEIGHT / 8] = {0};
            const uint8_t *left = plate_buf->data + y * plate_buf->header.stride;
            const uint8_t *right = strip_buf->data + y * strip_buf->header.stride;
            for (int x = 0; x < SCREEN_HEIGHT; x++) {
                const uint8_t luminance = x < ROOTS_HEIGHT ? left[x] : right[x - ROOTS_HEIGHT];
                line[x >> 3] |= (luminance < 128) << (x & 7);
            }
            changed = memcmp(line, roots_lines[y], sizeof(line)) != 0;
            if (changed) {
                memcpy(roots_lines[y], line, sizeof(line));
            }
        }
        if (changed && run < 0) {
            run = y;
        } else if (!changed && run >= 0) {
            const struct display_buffer_descriptor desc = {
                .buf_size = (y - run) * sizeof(roots_lines[0]),
                .width = SCREEN_HEIGHT,
                .pitch = SCREEN_HEIGHT,
                .height = y - run,
            };
            display_write(display, 0, run, &desc, roots_lines[run]);
            run = -1;
        }
    }
    return true;
}

// Clears the plate and draws the plant at its present age. Once its life is
// over, what is drawn is the start of the next generation, which takes over
// from then.
#if IS_ENABLED(CONFIG_EYELASH_ROOTS_TIMING)
static float roots_t;                // the age of the plant last drawn
static struct roots_life roots_life; // and its life
static uint32_t roots_draw_us;       // how long roots_draw() took for it
static void roots_sow(void);
#endif

#if IS_ENABLED(CONFIG_EYELASH_ROOTS_TIMING)
// To compare builds frame by frame, measuring draws the same frames whatever
// they cost: a fixed list of plants, one of each of the costlier kinds, each
// moved on exactly half a unit a frame.
static const uint32_t roots_bench_seeds[] = {0x1e, 0x16, 0x53, 0x0d, 0x22,
                                             0x19, 0x04, 0x06, 0x0c, 0x5c};
static int roots_bench_next;
static uint32_t roots_frames; // frames drawn of the plant on show
#endif

// Until when, in the plant's own time, the plate stays as last drawn, so that
// frames until then need not be drawn at all; 0 when it must be drawn.
static float roots_still;

static void roots_show(void) {
#if IS_ENABLED(CONFIG_EYELASH_ROOTS_TIMING)
    // Measuring draws every frame, so that runs can be compared.
    const float t = roots_frames++ * 0.5f;
#else
    const float t = (float)(k_uptime_get() - roots_sown_ms) / ROOTS_UNIT_MS;
    if (t < roots_still) {
        return;
    }
#endif
    memset(roots_buf, lv_color_luminance(LVGL_BACKGROUND), sizeof(roots_buf));
#if IS_ENABLED(CONFIG_EYELASH_ROOTS_TIMING)
    const uint32_t start = k_cycle_get_32();
#endif
    const struct roots_life life = roots_draw(roots_seed, roots_generation, t, roots_plot, NULL);
#if IS_ENABLED(CONFIG_EYELASH_ROOTS_TIMING)
    roots_draw_us = k_cyc_to_us_floor32(k_cycle_get_32() - start);
    roots_t = t;
    roots_life = life;
#endif
    // The picture stays as it is until life.still, but never past the end of
    // the plant's life, when the next one takes over.
    roots_still = MIN(life.still, life.ends);
    if (t >= life.ends) {
        roots_still = 0;
        roots_generation++;
        roots_sown_ms += (int64_t)(life.ends * ROOTS_UNIT_MS);
#if IS_ENABLED(CONFIG_EYELASH_ROOTS_TIMING)
        // To measure every kind, each life is followed by a new plant.
        roots_sow();
        return;
#endif
    }
    if (!roots_send_changed()) {
        lv_obj_invalidate(roots_canvas);
    }
}

#if IS_ENABLED(CONFIG_EYELASH_ROOTS_TIMING)
// How long the last frame took in all: drawing the plate and sending what
// changed to the screen.
static uint32_t roots_frame_us;
static void roots_show_timing(void);

static void roots_live(lv_timer_t *timer) {
    // The strip was redrawn with the last times; send that first, so that it
    // is not counted in this frame.
    lv_refr_now(NULL);
    const uint32_t start = k_cycle_get_32();
    roots_show();
    lv_refr_now(NULL);
    roots_frame_us = k_cyc_to_us_floor32(k_cycle_get_32() - start);
    LOG_INF("roots seed %08x gen %u t %d prime %d ends %d draw_us %u total_us %u", roots_seed,
            roots_generation, (int)(roots_t * 10), (int)(roots_life.prime * 10),
            (int)(roots_life.ends * 10), roots_draw_us, roots_frame_us);
    roots_show_timing();
}
#else
static void roots_live(lv_timer_t *timer) { roots_show(); }
#endif

static int roots_pace_nearest(int ms) {
    int best = 0;
    for (int i = 1; i < ARRAY_SIZE(roots_paces); i++) {
        if (abs(roots_paces[i] - ms) < abs(roots_paces[best] - ms)) {
            best = i;
        }
    }
    return best;
}

// Changes the pace to roots_paces[pace], keeping the plant at the age it has
// reached.
static void roots_set_pace(int pace) {
    const int64_t now = k_uptime_get();
    const float t = (float)(now - roots_sown_ms) / ROOTS_UNIT_MS;
    roots_pace = pace;
    roots_sown_ms = now - (int64_t)(t * ROOTS_UNIT_MS);
    if (roots_timer != NULL) {
        lv_timer_set_period(roots_timer, ROOTS_FRAME_MS);
    }
}

// Sows a new plant on new soil and keeps it living.
static void roots_sow(void) {
#if IS_ENABLED(CONFIG_EYELASH_ROOTS_TIMING)
    roots_seed = roots_bench_seeds[roots_bench_next++ % ARRAY_SIZE(roots_bench_seeds)];
    roots_frames = 0;
#else
    roots_seed = sys_rand32_get();
#endif
    roots_generation = 0;
    roots_sown_ms = k_uptime_get();
    roots_still = 0;
    roots_show();
    if (roots_timer == NULL) {
        roots_timer = lv_timer_create(roots_live, ROOTS_FRAME_MS, NULL);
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

static void roots_show_pace(void);

// Steps asked for by &faster and &slower and not yet taken, and a pace loaded
// from the settings and not yet put in use (or -1).
static atomic_t roots_pace_steps;
static atomic_t roots_pace_loaded = ATOMIC_INIT(-1);

static void roots_pace_work_cb(struct k_work *work) {
    if (roots_canvas == NULL) {
        return;
    }
    const int loaded = atomic_set(&roots_pace_loaded, -1);
    if (loaded >= 0 && loaded < ARRAY_SIZE(roots_paces)) {
        roots_set_pace(loaded);
    }
    const int steps = atomic_set(&roots_pace_steps, 0);
    if (steps != 0) {
        // The paces run from the fastest, so a step faster is a step back.
        roots_set_pace(CLAMP(roots_pace - steps, 0, (int)ARRAY_SIZE(roots_paces) - 1));
        roots_show_pace();
#if IS_ENABLED(CONFIG_SETTINGS)
        const uint16_t ms = roots_paces[roots_pace];
        settings_save_one("eyelash/roots_pace", &ms, sizeof(ms));
#endif
    }
}

static K_WORK_DEFINE(roots_pace_work, roots_pace_work_cb);

// Called by &faster (step 1) and &slower (step -1), on any thread.
void eyelash_roots_pace(int step) {
    atomic_add(&roots_pace_steps, step);
    k_work_submit_to_queue(zmk_display_work_q(), &roots_pace_work);
}

// A plant saved as the half went to sleep, to go on with when it wakes.
struct roots_line {
    uint32_t seed;
    uint32_t generation;
    float t; // its age, in roots_draw()'s time
};

#if IS_ENABLED(CONFIG_SETTINGS)
static struct roots_line roots_resume;
static bool roots_resuming;

// The settings are loaded before the screen is set up, so what they hold is
// just noted here, for roots_init() to start from. The pace is saved as its
// number of milliseconds, so that a change to the list of paces still finds
// the nearest.
static int roots_settings_set(const char *name, size_t len, settings_read_cb read_cb,
                              void *cb_arg) {
    if (strcmp(name, "roots_pace") == 0) {
        uint16_t ms;
        if (len != sizeof(ms) || read_cb(cb_arg, &ms, sizeof(ms)) != sizeof(ms)) {
            return -EINVAL;
        }
        if (roots_canvas == NULL) {
            roots_pace = roots_pace_nearest(ms);
        } else {
            atomic_set(&roots_pace_loaded, roots_pace_nearest(ms));
            k_work_submit_to_queue(zmk_display_work_q(), &roots_pace_work);
        }
        return 0;
    }
    if (strcmp(name, "roots_line") == 0) {
        if (len != sizeof(roots_resume) ||
            read_cb(cb_arg, &roots_resume, sizeof(roots_resume)) != sizeof(roots_resume)) {
            return -EINVAL;
        }
        roots_resuming = roots_canvas == NULL;
        return 0;
    }
    return -ENOENT;
}

SETTINGS_STATIC_HANDLER_DEFINE(eyelash_roots, "eyelash", NULL, roots_settings_set, NULL, NULL);
#endif

#if IS_ENABLED(CONFIG_SETTINGS) && IS_ENABLED(CONFIG_ZMK_SLEEP)
// Saves the plant as the half goes to sleep after a while idle. This is the
// only time it is saved, so the flash is written once a sleep, and the saved
// plant is deleted again when it wakes and goes on with it.
static int roots_sleep_listener(const zmk_event_t *eh) {
    const struct zmk_activity_state_changed *ev = as_zmk_activity_state_changed(eh);
    if (ev != NULL && ev->state == ZMK_ACTIVITY_SLEEP && roots_canvas != NULL) {
        const struct roots_line line = {
            .seed = roots_seed,
            .generation = roots_generation,
            .t = (float)(k_uptime_get() - roots_sown_ms) / ROOTS_UNIT_MS,
        };
        settings_save_one("eyelash/roots_line", &line, sizeof(line));
    }
    return ZMK_EV_EVENT_BUBBLE;
}

ZMK_LISTENER(eyelash_roots_sleep, roots_sleep_listener);
ZMK_SUBSCRIPTION(eyelash_roots_sleep, zmk_activity_state_changed);
#endif

static void roots_init(lv_obj_t *parent) {
    if (roots_pace < 0) {
        roots_pace = roots_pace_nearest(CONFIG_EYELASH_ROOTS_FRAME_SECONDS * 1000);
    }
#if IS_ENABLED(CONFIG_EYELASH_ROOTS_TIMING)
    roots_pace = 0; // measuring runs at the fastest pace
#endif
    roots_canvas = lv_canvas_create(parent);
    lv_obj_align(roots_canvas, LV_ALIGN_TOP_LEFT, 0, 0);
    lv_canvas_set_buffer(roots_canvas, roots_buf, ROOTS_HEIGHT, ROOTS_WIDTH,
                         CANVAS_COLOR_FORMAT);
#if IS_ENABLED(CONFIG_SETTINGS)
    if (roots_resuming) {
        // Woken from sleep: go on with the plant it slept with, and forget it,
        // so that Off or a reset from now on gives a new one.
        roots_resuming = false;
        roots_seed = roots_resume.seed;
        roots_generation = roots_resume.generation;
        roots_sown_ms = k_uptime_get() - (int64_t)(roots_resume.t * ROOTS_UNIT_MS);
        roots_show();
        roots_timer = lv_timer_create(roots_live, ROOTS_FRAME_MS, NULL);
        settings_delete("eyelash/roots_line");
        return;
    }
#endif
    roots_sow();
}

struct peripheral_status_state {
    bool connected;
};

#if IS_ENABLED(CONFIG_EYELASH_ROOTS_TIMING) && IS_ENABLED(CONFIG_CDC_ACM_DTE_RATE_CALLBACK_SUPPORT)
// For measuring with the half on USB: setting the console's baud rate to 1200,
// as Arduino tools do, restarts the half into its bootloader, so that new
// firmware can be copied on without pressing its reset button.
static void roots_dte_rate(const struct device *dev, uint32_t rate) {
    if (rate == 1200) {
        // As ZMK's &bootloader does.
#if IS_ENABLED(CONFIG_RETENTION_BOOT_MODE)
        bootmode_set(BOOT_MODE_TYPE_BOOTLOADER);
        sys_reboot(SYS_REBOOT_WARM);
#else
        sys_reboot(RST_UF2);
#endif
    }
}

static int roots_bootloader_init(void) {
    const struct device *console = DEVICE_DT_GET(DT_CHOSEN(zephyr_console));
    return device_is_ready(console) ? cdc_acm_dte_rate_callback_set(console, roots_dte_rate) : 0;
}

SYS_INIT(roots_bootloader_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
#endif

static int64_t roots_pace_shown_until; // when the strip stops showing the pace

static void draw_top(struct zmk_widget_status *widget);

static void roots_pace_hide_work_cb(struct k_work *work) {
    struct zmk_widget_status *widget;
    SYS_SLIST_FOR_EACH_CONTAINER(&widgets, widget, node) { draw_top(widget); }
}

static K_WORK_DELAYABLE_DEFINE(roots_pace_hide_work, roots_pace_hide_work_cb);

static void draw_top(struct zmk_widget_status *widget) {
    const struct status_state *state = &widget->state;
    lv_obj_t *canvas = band_begin(widget->scratch, widget->strip);

    lv_draw_label_dsc_t label_dsc;
    init_label_dsc(&label_dsc, LVGL_FOREGROUND, &lv_font_montserrat_16, LV_TEXT_ALIGN_RIGHT);

    // Draw battery
#if IS_ENABLED(CONFIG_EYELASH_ROOTS_TIMING)
    // Measuring is done on USB, so the charging bolt is left out to make room
    // for the times.
    struct status_state battery = *state;
    battery.charging = false;
    draw_battery(canvas, &battery);
#else
    draw_battery(canvas, state);
#endif

    // Draw output status, or for a moment after the plant's pace changes, the
    // new pace
#if IS_ENABLED(CONFIG_EYELASH_ROOTS_TIMING)
    // The last frame's times in milliseconds, drawing the plate and then all
    // of it, small, in place of the connection status.
    char timing[12];
    snprintf(timing, sizeof(timing), "%u/%u", roots_draw_us / 1000, roots_frame_us / 1000);
    if (k_uptime_get() >= roots_pace_shown_until) {
        lv_draw_label_dsc_t small_dsc;
        init_label_dsc(&small_dsc, LVGL_FOREGROUND, &lv_font_montserrat_10, LV_TEXT_ALIGN_RIGHT);
        canvas_draw_text(canvas, 0, 3, SCREEN_WIDTH, &small_dsc, timing);
    } else
#endif
    if (k_uptime_get() < roots_pace_shown_until) {
        char pace[8];
        const int ms = roots_paces[roots_pace];
        if (ms < 1000) {
            snprintf(pace, sizeof(pace), "0.%ds", ms / 100);
        } else {
            snprintf(pace, sizeof(pace), "%ds", ms / 1000);
        }
        canvas_draw_text(canvas, 0, 0, SCREEN_WIDTH, &label_dsc, pace);
    } else if (state->connected) {
        draw_bluetooth(canvas);
    } else {
        canvas_draw_text(canvas, 0, 0, SCREEN_WIDTH, &label_dsc, LV_SYMBOL_CLOSE);
    }

    band_end(widget->scratch, widget->strip);
}

#if IS_ENABLED(CONFIG_EYELASH_ROOTS_TIMING)
static void roots_show_timing(void) {
    struct zmk_widget_status *widget;
    SYS_SLIST_FOR_EACH_CONTAINER(&widgets, widget, node) { draw_top(widget); }
}
#endif

// Shows the plant's new pace in the status strip for a moment.
static void roots_show_pace(void) {
    roots_pace_shown_until = k_uptime_get() + ROOTS_PACE_SHOWN_MS;
    struct zmk_widget_status *widget;
    SYS_SLIST_FOR_EACH_CONTAINER(&widgets, widget, node) { draw_top(widget); }
    k_work_reschedule_for_queue(zmk_display_work_q(), &roots_pace_hide_work,
                                K_MSEC(ROOTS_PACE_SHOWN_MS));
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

    draw_top(widget);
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
    lv_obj_set_size(widget->obj, SCREEN_HEIGHT, SCREEN_WIDTH);
    widget->strip = band_create(widget->obj, widget->strip_buf, 0, STRIP_HEIGHT);
    widget->scratch = scratch_create(widget->obj, widget->scratch_buf, STRIP_HEIGHT);

    BUILD_ASSERT(STRIP_HEIGHT + ROOTS_HEIGHT == SCREEN_HEIGHT, "the plate fills the rest");
    roots_init(widget->obj);

    sys_slist_append(&widgets, &widget->node);
    widget_battery_status_init();
    widget_peripheral_status_init();

    return 0;
}

lv_obj_t *zmk_widget_status_obj(struct zmk_widget_status *widget) { return widget->obj; }
