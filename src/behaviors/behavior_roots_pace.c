/*
 * SPDX-License-Identifier: MIT
 */

// &faster and &slower: step the pace of the plants on the peripheral half's
// status screen. Like &replant, they are global behaviors, so pressing one on
// the central half runs it on the peripheral half too, where the plant is.

#define DT_DRV_COMPAT eyelash_behavior_roots_pace

#include <zephyr/device.h>
#include <drivers/behavior.h>
#include <zmk/behavior.h>

#if DT_HAS_COMPAT_STATUS_OKAY(DT_DRV_COMPAT)

#define HAS_PLANT                                                                                  \
    (IS_ENABLED(CONFIG_ZMK_DISPLAY) && IS_ENABLED(CONFIG_EYELASH_STATUS_SCREEN) &&                 \
     IS_ENABLED(CONFIG_ZMK_SPLIT) && !IS_ENABLED(CONFIG_ZMK_SPLIT_ROLE_CENTRAL))

#if HAS_PLANT
// In display/widgets/peripheral_status.c.
void eyelash_roots_pace(int step);
#endif

struct behavior_roots_pace_config {
    bool faster;
};

static int on_keymap_binding_pressed(struct zmk_behavior_binding *binding,
                                     struct zmk_behavior_binding_event event) {
#if HAS_PLANT
    const struct device *dev = zmk_behavior_get_binding(binding->behavior_dev);
    const struct behavior_roots_pace_config *config = dev->config;
    eyelash_roots_pace(config->faster ? 1 : -1);
#endif
    return ZMK_BEHAVIOR_OPAQUE;
}

static int on_keymap_binding_released(struct zmk_behavior_binding *binding,
                                      struct zmk_behavior_binding_event event) {
    return ZMK_BEHAVIOR_OPAQUE;
}

static const struct behavior_driver_api behavior_roots_pace_driver_api = {
    .binding_pressed = on_keymap_binding_pressed,
    .binding_released = on_keymap_binding_released,
    .locality = BEHAVIOR_LOCALITY_GLOBAL,
#if IS_ENABLED(CONFIG_ZMK_BEHAVIOR_METADATA)
    .get_parameter_metadata = zmk_behavior_get_empty_param_metadata,
#endif
};

#define ROOTS_PACE_INST(n)                                                                         \
    static const struct behavior_roots_pace_config behavior_roots_pace_config_##n = {              \
        .faster = DT_INST_PROP(n, faster),                                                         \
    };                                                                                             \
    BEHAVIOR_DT_INST_DEFINE(n, NULL, NULL, NULL, &behavior_roots_pace_config_##n, POST_KERNEL,     \
                            CONFIG_KERNEL_INIT_PRIORITY_DEFAULT,                                   \
                            &behavior_roots_pace_driver_api);

DT_INST_FOREACH_STATUS_OKAY(ROOTS_PACE_INST)

#endif /* DT_HAS_COMPAT_STATUS_OKAY(DT_DRV_COMPAT) */
