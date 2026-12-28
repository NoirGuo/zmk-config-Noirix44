// SPDX-License-Identifier: MIT
/* Included by damex esb_link.c for the Noirix44 standalone host image.
 *
 * The host half is an ESB central that also runs ZMK's BLE host stack (SDC).
 * Both share RADIO, so MPSL owns the peripheral and lends it to ESB in
 * timeslot grants. Every ESB radio call happens inside a grant; sends from
 * the split central are queued here and drained by the grant callback.
 *
 * Adapted from the validated Velvet dual-mode host implementation
 * (esb/slot.inc in zmk-config-elashvelvet), stripped to the central role.
 */
#include "timeslot.h"

static struct esb_config saved_radio;
static atomic_t in_slot;
static atomic_t radio_timeout, grants, starts, last_failure;
static atomic_t irq_off, ready_slots, radio_signals, end_slots;

void noirix44_radio_irq_seen(void);
void noirix44_radio_irq_seen(void) {
    atomic_inc(&radio_signals);
}

static void noirix44_arm_radio(void) {
    /* MPSL owns the RADIO vector and priority. Only arm the line inside our grant. */
    if (!NVIC_GetEnableIRQ(RADIO_IRQn)) {
        atomic_inc(&irq_off);
        NVIC_EnableIRQ(RADIO_IRQn);
    }
}

bool noirix44_slot_active(void);
bool noirix44_slot_active(void) {
    return atomic_get(&in_slot) != 0;
}

/* Preserve central replies across short grants. The producer side is
 * serialized by the reply path; the MPSL callback drains published slots. */
#define HOLD_COUNT 16
static struct esb_payload held[HOLD_COUNT];
static atomic_t head, tail;

int noirix44_slot_send(const struct esb_payload *payload);
int noirix44_slot_send(const struct esb_payload *payload) {
    unsigned int put = (unsigned int)atomic_get(&head);
    unsigned int next = (put + 1U) % HOLD_COUNT;
    if (next == (unsigned int)atomic_get(&tail)) {
        return -ENOMEM;
    }
    held[put] = *payload;
    atomic_set(&head, (atomic_val_t)next);
    return 0;
}

void noirix44_radio_timeout(void);
void noirix44_radio_timeout(void) {
    atomic_set(&radio_timeout, 1);
    atomic_set(&last_failure, -ETIMEDOUT);
}

bool noirix44_grant_retune(void);
bool noirix44_grant_retune(void) {
    uint32_t channel;
    return !noirix44_slot_active() || atomic_get(&radio_timeout) ||
           esb_get_rf_channel(&channel) || channel != hop_current_channel();
}

/* START, EXTEND_SUCCEEDED and the 1 ms tick run at MPSL priority. No worker
 * or ESB event IRQ can interrupt a submission or resume one after STOPPED. */
void noirix44_grant_service(void);
void noirix44_grant_service(void) {
    if (noirix44_grant_retune()) {
        return;
    }
    unsigned stop = (unsigned)atomic_get(&head);
    while ((unsigned)atomic_get(&tail) != stop) {
        unsigned take = (unsigned)atomic_get(&tail);
        int err = esb_write_payload(&held[take]);
        if (err) {
            break;
        }
        atomic_set(&tail, (atomic_val_t)((take + 1U) % HOLD_COUNT));
    }
}

static void ownership(zmk_split_esb_timeslot_callback_type_t signal) {
    if (signal == APP_TS_STOPPED) {
        if (!atomic_set(&in_slot, 0)) {
            return;
        }
        /* Snapshot sticky flags before shutdown; ESB may already have cleared them. */
        if (NRF_RADIO->EVENTS_READY) {
            atomic_inc(&ready_slots);
        }
        if (NRF_RADIO->EVENTS_END) {
            atomic_inc(&end_slots);
        }
        (void)esb_stop_rx();
        esb_disable();
        NVIC_ClearPendingIRQ(RADIO_IRQn);
        return;
    }
    atomic_inc(&grants);
    atomic_set(&radio_timeout, 0);
    int err = esb_init(&saved_radio);
    if (err) {
        atomic_set(&last_failure, err);
        return;
    }
    noirix44_arm_radio();
    err = esb_link_radio_setup();
    if (err) {
        atomic_set(&last_failure, err - 1000);
        esb_disable();
        return;
    }
    atomic_inc(&starts);
    atomic_set(&in_slot, 1);
    noirix44_grant_service();
}
