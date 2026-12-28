/* SPDX-License-Identifier: MIT */
#include <zephyr/kernel.h>
#include <zephyr/init.h>
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(noirix44_retarget, CONFIG_ZMK_LOG_LEVEL);

/* Provided by scripts/patch_esb_module.py (esb_link.c, peripheral role) and
 * the module's hop engine. */
extern int esb_link_retarget_base(const uint8_t addr[4]);
extern bool hop_link_acked(void);

/* Must match boards/shields/noirix44/noirix44_esb.dtsi and the host overlay. */
static const uint8_t dongle_base[4] = {0xC4, 0x7E, 0x91, 0x3A};
static const uint8_t host_base[4] = {0xD3, 0x5A, 0x8E, 0x27};

/* How long to stay on one target with no acknowledged packet before trying
 * the other one. Covers a full channel sweep on the right address. */
#define NOIRIX44_RETARGET_MS 2500

static bool on_host_target;
static int64_t last_acked_ms;

static void retarget_work_fn(struct k_work *work);

static K_WORK_DELAYABLE_DEFINE(retarget_work, retarget_work_fn);

static void retarget_work_fn(struct k_work *work) {
    int64_t now = k_uptime_get();
    if (hop_link_acked()) {
        last_acked_ms = now;
    } else if (now - last_acked_ms >= NOIRIX44_RETARGET_MS) {
        on_host_target = !on_host_target;
        int err = esb_link_retarget_base(on_host_target ? host_base : dongle_base);
        LOG_WRN("ESB target -> %s (%d)", on_host_target ? "left-host" : "dongle", err);
        last_acked_ms = now;
    }
    k_work_reschedule(k_work_delayable_from_work(work), K_MSEC(1000));
}

static int noirix44_retarget_init(void) {
    last_acked_ms = k_uptime_get();
    k_work_reschedule(&retarget_work, K_MSEC(1000));
    return 0;
}

SYS_INIT(noirix44_retarget_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
