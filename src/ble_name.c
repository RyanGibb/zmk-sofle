/*
 * SPDX-License-Identifier: MIT
 *
 * The Bluetooth stack saves the device name in the settings area the first
 * time it starts, and from then on prefers the saved copy over the one built
 * into the firmware. This puts the configured name back if they differ, so
 * that changing CONFIG_ZMK_KEYBOARD_NAME takes effect without a settings
 * reset (which would also wipe every pairing).
 */

#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/init.h>
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/logging/log.h>

#include <zmk/ble.h>

LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

static void ble_name_work_cb(struct k_work *work) {
    if (strcmp(bt_get_name(), CONFIG_ZMK_KEYBOARD_NAME) != 0) {
        LOG_INF("Renaming from saved \"%s\" to \"%s\"", bt_get_name(), CONFIG_ZMK_KEYBOARD_NAME);
        zmk_ble_set_device_name(CONFIG_ZMK_KEYBOARD_NAME);
    }
}

static K_WORK_DELAYABLE_DEFINE(ble_name_work, ble_name_work_cb);

static int ble_name_init(void) {
    // Give the stack time to load its saved settings first.
    k_work_schedule(&ble_name_work, K_SECONDS(2));
    return 0;
}

SYS_INIT(ble_name_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
