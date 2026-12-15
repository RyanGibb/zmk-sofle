// Tells the computer which commit the firmware was built from when it asks,
// over the raw HID channel from zmk-raw-hid: a report starting 'V' gets back
// 'V', then CONFIG_EYELASH_FIRMWARE_REV, then a zero byte. scripts/firmware-rev
// asks, over USB or Bluetooth.

#include <string.h>

#include <zephyr/kernel.h>
#include <zmk/event_manager.h>
#include <raw_hid/events.h>

// Answered from the system work queue rather than in the listener: the
// question arrives on the USB or Bluetooth stack's own thread, and sending on
// USB waits for that same thread to finish the last transfer.
static void version_hid_reply(struct k_work *work) {
    // Static: the report outlives this call on its way out over USB.
    static uint8_t report[CONFIG_RAW_HID_REPORT_SIZE];

    memset(report, 0, sizeof(report));
    report[0] = 'V';
    strncpy((char *)&report[1], CONFIG_EYELASH_FIRMWARE_REV, sizeof(report) - 2);
    raise_raw_hid_sent_event((struct raw_hid_sent_event){.data = report, .length = sizeof(report)});
}

static K_WORK_DEFINE(version_hid_work, version_hid_reply);

static int version_hid_listener(const zmk_event_t *eh) {
    struct raw_hid_received_event *event = as_raw_hid_received_event(eh);
    if (!event || event->length == 0) {
        return ZMK_EV_EVENT_BUBBLE;
    }
    // The computer writes the report number, zero, before the report. USB
    // drops it on the way; Bluetooth (BlueZ) passes it on.
    const uint8_t *data = event->data;
    uint8_t length = event->length;
    if (data[0] == 0 && length > 1) {
        data++;
        length--;
    }
    if (data[0] == 'V') {
        k_work_submit(&version_hid_work);
    }
    return ZMK_EV_EVENT_BUBBLE;
}

ZMK_LISTENER(version_hid, version_hid_listener);
ZMK_SUBSCRIPTION(version_hid, raw_hid_received_event);
