/* SPDX-License-Identifier: MIT
 * Noirix44 left-half dual-image selector. Linked at 0x26000 (ZMK's nrfmicro
 * code partition start; the Adafruit UF2 bootloader jumps here after reset).
 * Picks slot A or slot B from the mode journal, validates vector + CRC32
 * against the descriptor table at 0x26F00 and jumps; falls back to the other
 * slot if the recorded one is invalid, and asks the bootloader for DFU mode
 * when neither slot is usable.
 */
#include <stdbool.h>
#include <stdint.h>

#include "../src/noirix44_dual.h"

extern uint32_t selector_stack;
void select_image(void);

__attribute__((naked, noreturn)) void selector_reset(void) {
    __asm volatile("cpsid i\nb select_image");
}

__attribute__((used, section(".vectors")))
static const uintptr_t vectors[] = {(uintptr_t)&selector_stack, (uintptr_t)selector_reset};

static uint32_t crc32(const uint8_t *p, uint32_t len) {
    uint32_t crc = 0xffffffffu;
    while (len--) {
        crc ^= *p++;
        for (unsigned n = 0; n < 8; n++) {
            crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
        }
    }
    return ~crc;
}

static bool vector_valid(uint32_t sp, uint32_t pc, uint32_t base, uint32_t end) {
    return sp > 0x20000000u && sp <= 0x20040000u && !(sp & 7u) && (pc & 1u) && (pc & ~1u) >= base &&
           (pc & ~1u) < end;
}

static bool usable(const struct noirix44_image_descriptor *d, unsigned mode) {
    uint32_t base = mode ? NOIRIX44_SLOT_B_START : NOIRIX44_SLOT_A_START;
    uint32_t limit = mode ? NOIRIX44_SLOT_B_LIMIT : NOIRIX44_SLOT_A_LIMIT;
    if (d->mode != mode || d->base != base || d->length < 8 || d->length > limit - base) {
        return false;
    }
    const uint32_t *v = (const uint32_t *)base;
    return vector_valid(v[0], v[1], base, base + d->length) &&
           crc32((const uint8_t *)base, d->length) == d->crc;
}

static unsigned read_mode(void) {
    const volatile uint32_t *w = (const volatile uint32_t *)NOIRIX44_MODE_JOURNAL;
    unsigned mode = 0;
    for (uint32_t i = 0; i + 1u < NOIRIX44_PAGE_SIZE / 4u; i += 2u) {
        uint32_t a = w[i];
        uint32_t b = w[i + 1u];
        if (b == ~a && (a == NOIRIX44_MODE_MAGIC || a == (NOIRIX44_MODE_MAGIC | 1u))) {
            mode = a & 1u;
        }
    }
    return mode;
}

__attribute__((naked, noreturn)) static void jump(uint32_t base __attribute__((unused))) {
    __asm volatile("cpsid i\n"
                   "ldr r1, =0xe000e010\nmovs r2, #0\nstr r2, [r1]\n"
                   "ldr r1, =0xe000ed04\nldr r2, =0x0a000000\nstr r2, [r1]\n"
                   "ldr r1, =0xe000e180\nldr r2, =0xffffffff\nstr r2, [r1]\nstr r2, [r1, #4]\n"
                   "ldr r1, =0xe000e280\nstr r2, [r1]\nstr r2, [r1, #4]\n"
                   "ldr r1, =0xe000ed08\nstr r0, [r1]\ndsb\nisb\n"
                   "movs r3, #0\nmsr control, r3\nmsr basepri, r3\nmsr faultmask, r3\nisb\n"
                   "ldmia r0, {r1, r2}\nmsr msp, r1\n"
                   "ldr r3, =0xffffffff\nmov lr, r3\nbx r2\n");
}

static __attribute__((noreturn)) void enter_bootloader(void) {
    /* Adafruit nRF52 bootloader: GPREGRET == 0x57 requests DFU on reset. */
    *(volatile uint32_t *)0x4000051cu = 0x57u;
    __asm volatile("dsb" ::: "memory");
    *(volatile uint32_t *)0xe000ed0cu = 0x05fa0004u;
    __asm volatile("dsb" ::: "memory");
    for (;;) {
    }
}

void select_image(void) {
    const struct noirix44_image_table *t = (const void *)NOIRIX44_SELECTOR_META;
    if (t->magic == NOIRIX44_META_MAGIC && t->version == 1u && t->count == 2u) {
        unsigned mode = read_mode();
        if (usable(&t->image[mode], mode)) {
            jump(t->image[mode].base);
        }
        if (usable(&t->image[mode ^ 1u], mode ^ 1u)) {
            jump(t->image[mode ^ 1u].base);
        }
    }
    enter_bootloader();
}
