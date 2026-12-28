/* SPDX-License-Identifier: MIT
 * Noirix44 standalone host (left half, slot B): deferred ESB start.
 *
 * The host image runs ZMK's BLE host stack (SoftDevice Controller) next to
 * the ESB central link. ESB only gets RADIO through MPSL timeslot grants,
 * which are available after the BLE controller has started, so the timeslot
 * session is opened from a delayed work item instead of at SYS_INIT.
 */
#include <zephyr/kernel.h>
#include <zephyr/init.h>
#include <zephyr/sys/atomic.h>

#include <stdbool.h>

/* Provided by the patched damex module (central role). */
extern int esb_link_set_enabled(bool enabled);

static atomic_t esb_allowed;

bool noirix44_host_esb_allowed(void);
bool noirix44_host_esb_allowed(void) {
    return atomic_get(&esb_allowed) != 0;
}

static void start_work_fn(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(start_work, start_work_fn);

static void start_work_fn(struct k_work *work) {
    ARG_UNUSED(work);
    atomic_set(&esb_allowed, 1);
    int err = esb_link_set_enabled(true);
    if (err) {
        k_work_reschedule(&start_work, K_SECONDS(1));
    }
}

static int noirix44_host_init(void) {
    k_work_reschedule(&start_work, K_MSEC(800));
    return 0;
}

SYS_INIT(noirix44_host_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
