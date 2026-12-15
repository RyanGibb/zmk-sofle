/*
 * SPDX-License-Identifier: MIT
 */

// &idle: puts both halves to sleep now, as the idle timeout would, so any key
// wakes them. It is a global behavior, so it runs on the peripheral half too.
// It sleeps once the key is let go, and a moment after, so that the key is up
// and will not wake the half straight away, and so that the central half has
// passed the release to the peripheral half first.

#define DT_DRV_COMPAT eyelash_behavior_idle

#include <zephyr/device.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/poweroff.h>
#include <drivers/behavior.h>
#include <zmk/behavior.h>
#include <zmk/pm.h>

#if DT_HAS_COMPAT_STATUS_OKAY(DT_DRV_COMPAT)

// What the idle timeout does in app/src/activity.c: suspend the devices but
// the ones that wake the half, such as the keys, then power off.
static void idle_work_handler(struct k_work *work) {
    if (zmk_pm_suspend_devices() < 0) {
        zmk_pm_resume_devices();
        return;
    }
    sys_poweroff();
}

static K_WORK_DELAYABLE_DEFINE(idle_work, idle_work_handler);

static int on_keymap_binding_pressed(struct zmk_behavior_binding *binding,
                                     struct zmk_behavior_binding_event event) {
    return ZMK_BEHAVIOR_OPAQUE;
}

static int on_keymap_binding_released(struct zmk_behavior_binding *binding,
                                      struct zmk_behavior_binding_event event) {
    k_work_reschedule(&idle_work, K_MSEC(500));
    return ZMK_BEHAVIOR_OPAQUE;
}

static const struct behavior_driver_api behavior_idle_driver_api = {
    .binding_pressed = on_keymap_binding_pressed,
    .binding_released = on_keymap_binding_released,
    .locality = BEHAVIOR_LOCALITY_GLOBAL,
#if IS_ENABLED(CONFIG_ZMK_BEHAVIOR_METADATA)
    .get_parameter_metadata = zmk_behavior_get_empty_param_metadata,
#endif
};

BEHAVIOR_DT_INST_DEFINE(0, NULL, NULL, NULL, NULL, POST_KERNEL, CONFIG_KERNEL_INIT_PRIORITY_DEFAULT,
                        &behavior_idle_driver_api);

#endif /* DT_HAS_COMPAT_STATUS_OKAY(DT_DRV_COMPAT) */
