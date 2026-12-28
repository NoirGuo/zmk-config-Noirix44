/* SPDX-License-Identifier: MIT
 * Noirix44 left half: mode switch chord + mode journal.
 *
 * Chord: hold the first row's 1st key (row 0 col 0) together with the 6th key
 * (row 0 col 5) for at least 2 seconds, then release both. Detected at the
 * matrix layer, independent of layers, keymap or the wireless link.
 *
 * The 6th key is swallowed while the chord is held; the 1st key's press was
 * already delivered before the pair was recognised, so it still taps normally
 * (ESC on the default layer).
 *
 * On release the next mode is written as {magic|mode, ~(magic|mode)} into the
 * mode journal page and the half reboots; the selector firmware picks the
 * image for the recorded mode.
 */
#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/flash.h>
#include <zephyr/storage/flash_map.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/reboot.h>

#include <string.h>

#include "../src/noirix44_dual.h"

LOG_MODULE_REGISTER(noirix44_dual, CONFIG_ZMK_LOG_LEVEL);

BUILD_ASSERT(FIXED_PARTITION_OFFSET(noirix44_mode_journal) == NOIRIX44_MODE_JOURNAL,
             "mode journal partition must sit at NOIRIX44_MODE_JOURNAL");
BUILD_ASSERT(FIXED_PARTITION_SIZE(noirix44_mode_journal) == NOIRIX44_PAGE_SIZE,
             "mode journal partition must be one page");

#define CHORD_HOLD_MS 2000

#if CONFIG_NOIRIX44_DUAL_TARGET == 0
#define NEXT_MODE 1u /* slot A (dongle peripheral) -> standalone host */
#else
#define NEXT_MODE 0u /* standalone host -> dongle peripheral */
#endif

static struct {
    uint32_t held;
    bool armed;
    bool swallowed;
    bool pending;
    int64_t started;
} chord;

static void switch_work_fn(struct k_work *work);

static K_WORK_DEFINE(switch_work, switch_work_fn);

static void switch_work_fn(struct k_work *work) {
    ARG_UNUSED(work);
    const struct device *flash = FIXED_PARTITION_DEVICE(noirix44_mode_journal);
    if (!device_is_ready(flash)) {
        LOG_ERR("mode journal flash not ready");
        return;
    }
    uint32_t value = NOIRIX44_MODE_MAGIC | NEXT_MODE;
    uint32_t record[2] = {value, ~value};
    uint32_t readback[2] = {0};
    int err = flash_erase(flash, NOIRIX44_MODE_JOURNAL, NOIRIX44_PAGE_SIZE);
    if (!err) {
        err = flash_write(flash, NOIRIX44_MODE_JOURNAL, record, sizeof(record));
    }
    if (!err) {
        err = flash_read(flash, NOIRIX44_MODE_JOURNAL, readback, sizeof(readback));
    }
    if (err || memcmp(record, readback, sizeof(record)) != 0) {
        LOG_ERR("mode journal write failed (%d)", err);
        return;
    }
    LOG_WRN("switching left half to mode %u", NEXT_MODE);
    sys_reboot(SYS_REBOOT_COLD);
}

bool noirix44_dual_matrix_event(uint32_t row, uint32_t col, bool pressed) {
    if (row > 3u || col > 5u) {
        return false;
    }
    unsigned position = (unsigned)(row * 6u + col);
    const uint32_t key_first = 1u << 0;
    const uint32_t key_last = 1u << 5;
    bool consume = position == 5u && chord.swallowed;

    if (pressed) {
        chord.held |= 1u << position;
    } else {
        chord.held &= ~(1u << position);
    }
    if (pressed && position == 5u &&
        (chord.held & (key_first | key_last)) == (key_first | key_last) && !chord.swallowed) {
        chord.swallowed = true;
        chord.armed = true;
        chord.started = k_uptime_get();
        consume = true;
    }
    if (chord.held & ~(key_first | key_last)) {
        chord.armed = false;
        chord.pending = false;
    }
    if (!pressed && (position == 5u || position == 0u) && chord.armed) {
        chord.pending = (k_uptime_get() - chord.started) >= CHORD_HOLD_MS;
        chord.armed = false;
    }
    if (!pressed && position == 5u) {
        chord.swallowed = false;
    }
    if (!chord.held && chord.pending) {
        chord.pending = false;
        k_work_submit(&switch_work);
    }
    return consume;
}
