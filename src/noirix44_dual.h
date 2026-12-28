/* SPDX-License-Identifier: MIT
 * Noirix44 left-half dual-image flash layout (nrfmicro, Adafruit BL + S140).
 *
 * 0x26000  selector     (this firmware, one page, descriptor table at 0x26F00)
 * 0x27000  slot A       ESB peripheral image (dongle mode)      256 KiB
 * 0x67000  slot B       standalone host image (ESB central)    512 KiB
 * 0xE7000  slot B NVS   host settings                           16 KiB
 * 0xEB000  mode journal {magic|mode, ~(magic|mode)} records       4 KiB
 * 0xEC000  slot A NVS   peripheral settings (original ZMK NVS)  32 KiB
 * 0xF4000  bootloader   Adafruit nRF52 UF2 bootloader           48 KiB
 *
 * The packager (dual/package.py) parses these defines; keep the
 * "#define NOIRIX44_<NAME> 0x...." format.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define NOIRIX44_SELECTOR_START 0x26000u
#define NOIRIX44_SELECTOR_META 0x26f00u
#define NOIRIX44_SLOT_A_START 0x27000u
#define NOIRIX44_SLOT_A_LIMIT 0x67000u
#define NOIRIX44_SLOT_B_START 0x67000u
#define NOIRIX44_SLOT_B_LIMIT 0xe7000u
#define NOIRIX44_SLOT_B_NVS 0xe7000u
#define NOIRIX44_MODE_JOURNAL 0xeb000u
#define NOIRIX44_SLOT_A_NVS 0xec000u
#define NOIRIX44_BL_START 0xf4000u
#define NOIRIX44_PAGE_SIZE 0x1000u
#define NOIRIX44_META_MAGIC 0x4e584432u
#define NOIRIX44_MODE_MAGIC 0x4e584c34u

struct noirix44_image_descriptor {
    uint32_t mode;
    uint32_t base;
    uint32_t length;
    uint32_t crc;
};

struct noirix44_image_table {
    uint32_t magic;
    uint32_t version;
    uint32_t count;
    uint32_t reserved;
    struct noirix44_image_descriptor image[2];
};

/* Mode-switch chord hook, called from the patched ZMK matrix path
 * (scripts/patch_zmk.py). Returns true when the event is consumed. */
bool noirix44_dual_matrix_event(uint32_t row, uint32_t col, bool pressed);
