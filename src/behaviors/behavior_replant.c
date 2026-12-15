/*
 * SPDX-License-Identifier: MIT
 */

// &replant: sows a new plant on the peripheral half's status screen. It is a
// global behavior, so pressing it on the central half runs it on the
// peripheral half too, where the plant is.

#define DT_DRV_COMPAT eyelash_behavior_replant

#include <zephyr/device.h>
#include <drivers/behavior.h>
#include <zmk/behavior.h>

#if DT_HAS_COMPAT_STATUS_OKAY(DT_DRV_COMPAT)

#define HAS_PLANT                                                                                  \
    (IS_ENABLED(CONFIG_ZMK_DISPLAY) && IS_ENABLED(CONFIG_EYELASH_STATUS_SCREEN) &&                 \
     IS_ENABLED(CONFIG_ZMK_SPLIT) && !IS_ENABLED(CONFIG_ZMK_SPLIT_ROLE_CENTRAL))

#if HAS_PLANT
// In display/widgets/peripheral_status.c.
void eyelash_roots_replant(void);
#endif

static int on_keymap_binding_pressed(struct zmk_behavior_binding *binding,
                                     struct zmk_behavior_binding_event event) {
#if HAS_PLANT
    eyelash_roots_replant();
#endif
    return ZMK_BEHAVIOR_OPAQUE;
}

static int on_keymap_binding_released(struct zmk_behavior_binding *binding,
                                      struct zmk_behavior_binding_event event) {
    return ZMK_BEHAVIOR_OPAQUE;
}

static const struct behavior_driver_api behavior_replant_driver_api = {
    .binding_pressed = on_keymap_binding_pressed,
    .binding_released = on_keymap_binding_released,
    .locality = BEHAVIOR_LOCALITY_GLOBAL,
#if IS_ENABLED(CONFIG_ZMK_BEHAVIOR_METADATA)
    .get_parameter_metadata = zmk_behavior_get_empty_param_metadata,
#endif
};

BEHAVIOR_DT_INST_DEFINE(0, NULL, NULL, NULL, NULL, POST_KERNEL, CONFIG_KERNEL_INIT_PRIORITY_DEFAULT,
                        &behavior_replant_driver_api);

#endif /* DT_HAS_COMPAT_STATUS_OKAY(DT_DRV_COMPAT) */
