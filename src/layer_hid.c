// Tells the computer which layers are on whenever that changes, over the raw
// HID channel from zmk-raw-hid: 'L', then the name of each layer that is on,
// top first, each ending in a zero byte. The computer decides what to show.

#include <string.h>

#include <zmk/event_manager.h>
#include <zmk/events/layer_state_changed.h>
#include <zmk/keymap.h>
#include <raw_hid/events.h>

static int layer_hid_listener(const zmk_event_t *eh) {
    // Static: the report outlives this call on its way out over USB.
    static uint8_t report[CONFIG_RAW_HID_REPORT_SIZE];
    size_t at = 1;

    memset(report, 0, sizeof(report));
    report[0] = 'L';
    for (int index = ZMK_KEYMAP_LAYERS_LEN - 1; index >= 0; index--) {
        zmk_keymap_layer_id_t id = zmk_keymap_layer_index_to_id(index);
        if (id == ZMK_KEYMAP_LAYER_ID_INVAL || !zmk_keymap_layer_active(id)) {
            continue;
        }
        const char *name = zmk_keymap_layer_name(id);
        size_t len = name ? strlen(name) : 0;
        // Leave room for this name's zero byte and the final one.
        if (len == 0 || at + len + 2 > sizeof(report)) {
            continue;
        }
        memcpy(&report[at], name, len);
        at += len + 1;
    }

    raise_raw_hid_sent_event((struct raw_hid_sent_event){.data = report, .length = sizeof(report)});
    return ZMK_EV_EVENT_BUBBLE;
}

ZMK_LISTENER(layer_hid, layer_hid_listener);
ZMK_SUBSCRIPTION(layer_hid, zmk_layer_state_changed);
