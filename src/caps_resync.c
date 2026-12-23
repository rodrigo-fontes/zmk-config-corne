/*
 * Resend the lock-key state (Caps Lock) to the right half after it (re)connects.
 *
 * ZMK only forwards the HID indicators when the computer changes them, so a right half that
 * reboots, wakes from deep sleep or comes back in range would not know Caps Lock is already on.
 * The write is dropped until the GATT handles of the right half are discovered, hence the
 * retries; the right half ignores repeated values.
 *
 * SPDX-License-Identifier: MIT
 */

#include <zephyr/bluetooth/conn.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>

#include <zmk/hid_indicators.h>
#include <zmk/split/central.h>

static const uint16_t resend_delay_ms[] = {1000, 2000, 3000}; /* 1 s, 3 s and 6 s after connecting */
static uint8_t resend_step; /* system work queue only, except the reset on connect */

static void resend_cb(struct k_work *work) {
    zmk_split_central_update_hid_indicator(zmk_hid_indicators_get_current_profile());

    if (++resend_step < ARRAY_SIZE(resend_delay_ms)) {
        k_work_schedule(k_work_delayable_from_work(work), K_MSEC(resend_delay_ms[resend_step]));
    }
}
static K_WORK_DELAYABLE_DEFINE(resend_work, resend_cb);

static void on_connected(struct bt_conn *conn, uint8_t err) {
    struct bt_conn_info info;

    /* The left half is the BLE central only towards the right half, never towards a computer. */
    if (err || bt_conn_get_info(conn, &info) || info.role != BT_CONN_ROLE_CENTRAL) {
        return;
    }
    resend_step = 0;
    k_work_reschedule(&resend_work, K_MSEC(resend_delay_ms[0]));
}

BT_CONN_CB_DEFINE(caps_resync_conn_cb) = {
    .connected = on_connected,
};
