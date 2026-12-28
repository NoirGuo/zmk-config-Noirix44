#!/usr/bin/env python3
"""Patch the ESB split module and sdk-nrf for the Noirix44 standalone host.

The host (left half, slot B) is an ESB central receiving the right half while
ZMK runs BLE (SoftDevice Controller) for the PC link. Both share RADIO, so
ESB runs inside MPSL timeslot grants. Ported from the validated Velvet
dual-mode sources; timeslot.c/h are Nordic sample code downloaded from the
pinned badjeff mirror at build time and verified by sha256.

Usage:
    python3 scripts/patch_esb_coexist.py <module_dir> <nrf_dir>
"""
import hashlib
import re
import sys
import time
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SLOT_INC = ROOT / "src" / "coexist" / "slot.inc"
SESSION_INC = ROOT / "src" / "coexist" / "session.inc"

TIMESLOT_BASE = (
    "https://raw.githubusercontent.com/badjeff/zmk-feature-split-esb/"
    "63800890d4e739fc6462fdc18ae1352ff0db20d6/src/split/esb/"
)
TIMESLOT_FILES = {
    "timeslot.c": "5d0e4ed34dd706a47224569322727f8bacf2bb733302daf05bb188d865cf6edf",
    "timeslot.h": "3c8316cd893c435044219af45f75757f00929e074e5594b2bd7b98d205b28c7f",
}


def sha256(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def fetch_timeslot(dest_dir):
    for name, digest in TIMESLOT_FILES.items():
        dest = dest_dir / name
        if dest.exists() and sha256(dest) == digest:
            print("timeslot already pinned:", dest)
            continue
        data = None
        for attempt in range(4):
            try:
                with urllib.request.urlopen(TIMESLOT_BASE + name, timeout=60) as response:
                    data = response.read()
                break
            except Exception as exc:  # noqa: BLE001 - retry any network error
                print(f"download {name} attempt {attempt + 1} failed: {exc}")
                time.sleep(2)
        if data is None or hashlib.sha256(data).hexdigest() != digest:
            raise SystemExit(f"{name}: download failed or sha256 mismatch")
        dest.write_bytes(data)
        print("downloaded", dest)


def swap_text(text, old, new, where):
    found = text.count(old)
    if found != 1:
        raise ValueError(f"{where}: expected 1 occurrence of {old[:70]!r}, found {found}")
    return text.replace(old, new, 1)


def swap(path, old, new):
    path.write_text(swap_text(path.read_text(), old, new, str(path)))


def replace_range(path, start_marker, end_marker, body, from_marker=None):
    text = path.read_text()
    base = text.index(from_marker) if from_marker else 0
    start = text.index(start_marker, base)
    end = text.index(end_marker, start)
    path.write_text(text[:start] + body + text[end:])


def patch_module_glue(module):
    # Relay events (battery-history compiles them in) need the larger stack
    # accounting the Velvet integration validated; wire formats stay untouched.
    swap(module / "CMakeLists.txt", "-Wstack-usage=256", "-Wstack-usage=768")
    with (module / "CMakeLists.txt").open("a") as out:
        out.write(
            "\nif(CONFIG_ZMK_SPLIT_ESB)\n"
            "  target_sources(app PRIVATE ${CMAKE_CURRENT_LIST_DIR}/src/timeslot.c)\n"
            "endif()\n"
        )
    # The BLE host build uses the pre-patched badjeff sdk-nrf; do not let the
    # module's cmake run `west patch` against it.
    (module / "modules" / "modules.cmake").write_text("# SDK already patched for SDC\n")
    swap(
        module / "Kconfig",
        "    select ESB\n",
        "    select ESB\n"
        "    select ESB_DYNAMIC_INTERRUPTS\n"
        "    select DYNAMIC_INTERRUPTS\n"
        "    select DYNAMIC_DIRECT_INTERRUPTS\n"
        "    select MPSL_DYNAMIC_INTERRUPTS\n"
        "    select MPSL_ASSERT_HANDLER\n",
    )


def patch_module_sources(module):
    src = module / "src"
    (src / "noirix44_slot.inc").write_text(SLOT_INC.read_text())

    link = src / "esb_link.c"
    swap(
        link,
        "int esb_link_init(esb_link_rx_callback_t callback) {",
        '#include "noirix44_slot.inc"\n\nint esb_link_init(esb_link_rx_callback_t callback) {',
    )
    text = link.read_text()
    start = text.index("    error = esb_init(&config);")
    end = text.index("    hop_start();\n", start)
    text = (
        text[:start]
        + "    saved_radio = config;\n"
        + "    zmk_split_esb_timeslot_init(ownership);\n"
        + text[end + len("    hop_start();\n"):]
    )
    link.write_text(text)
    replace_range(
        link,
        "        int stop_error = esb_stop_rx();",
        "        esb_stat_tx_cleared();",
        "        zmk_split_esb_timeslot_close_session();\n",
    )
    replace_range(
        link,
        "    int start_error = esb_link_role_start();",
        "    hop_start();\n",
        "    zmk_split_esb_timeslot_open_session();\n",
    )
    swap(
        link,
        "    if (atomic_get(&link_ready) == 0) {",
        "    extern bool noirix44_host_esb_allowed(void);\n"
        "    if (!noirix44_host_esb_allowed()) {\n"
        "        return 0;\n"
        "    }\n"
        "    if (atomic_get(&link_ready) == 0) {",
    )

    # Channel changes are applied by esb_link_radio_setup() at the next grant.
    text = (src / "hop.c").read_text()
    start = text.index("/* Retune with")
    end = text.index("uint8_t hop_current_channel", start)
    (src / "hop.c").write_text(
        text[:start]
        + "/* The next grant reads hop_index in esb_link_radio_setup. */\n"
        + "void apply_hop_channel(void) {}\n\n"
        + text[end:]
    )

    # No exclusive RADIO boot survey while BLE owns RADIO: restore the
    # persisted mask and let the first grant tune.
    hop_central = src / "hop_central.c"
    text = hop_central.read_text()
    base = text.index("void hop_boot_mask(void)")
    start = text.index("    uint8_t channels[HOP_COUNT];", base)
    end = text.index("    /* Pre-traffic:", start)
    hop_central.write_text(
        text[:start]
        + "    /* Restore the persisted mask without touching BLE-owned RADIO. */\n"
        + "    (void)survey_threshold_dbm;\n"
        + "    if (hop_policy_mask_active_count(pending_mask, HOP_COUNT) == HOP_COUNT) return;\n"
        + text[end:]
    )

    swap(
        src / "esb_link_central.c",
        "    int error = esb_write_payload(payload);",
        "    extern int noirix44_slot_send(const struct esb_payload *);\n"
        "    int error = noirix44_slot_send(payload);",
    )


def patch_timeslot(ts, nrf_esb):
    for key, value in [
        ("CONFIG_ZMK_SPLIT_ESB_TIMESLOT_REQUEST_TIMEOUT_US", "1000000"),
        ("CONFIG_ZMK_SPLIT_ESB_TIMESLOT_LENGTH_US", "5000"),
        ("CONFIG_ZMK_SPLIT_ESB_TIMESLOT_EXT_MARGIN_MARGIN", "2000"),
        ("CONFIG_ZMK_SPLIT_ESB_TIMESLOT_REQ_EARLIEST_MARGIN", "1000"),
        ("MPSL_TIMESLOT_HFCLK_CFG_NO_GUARANTEE", "MPSL_TIMESLOT_HFCLK_CFG_XTAL_GUARANTEED"),
    ]:
        swap(ts, key, value)

    # Grant service: drain the hold queue and end grants that need a retune.
    swap(
        ts,
        "static volatile bool m_in_timeslot = false;",
        "static volatile bool m_in_timeslot = false;\n"
        "extern void noirix44_grant_service(void);\n"
        "extern bool noirix44_grant_retune(void);\n"
        "static void noirix44_quiet_timer(void) {\n"
        "    nrf_timer_int_disable(NRF_TIMER0, NRF_TIMER_INT_COMPARE0_MASK |\n"
        "                          NRF_TIMER_INT_COMPARE1_MASK | NRF_TIMER_INT_COMPARE2_MASK);\n"
        "    nrf_timer_event_clear(NRF_TIMER0, NRF_TIMER_EVENT_COMPARE0);\n"
        "    nrf_timer_event_clear(NRF_TIMER0, NRF_TIMER_EVENT_COMPARE1);\n"
        "    nrf_timer_event_clear(NRF_TIMER0, NRF_TIMER_EVENT_COMPARE2);\n"
        "}",
    )
    anchor = "                signal_callback_return_param.callback_action = MPSL_TIMESLOT_SIGNAL_ACTION_EXTEND;"
    swap(
        ts,
        anchor,
        "                if (noirix44_grant_retune()) {\n"
        "                    nrf_timer_int_disable(NRF_TIMER0, NRF_TIMER_INT_COMPARE1_MASK);\n"
        "                    nrf_timer_event_clear(NRF_TIMER0, NRF_TIMER_EVENT_COMPARE1);\n"
        "                    set_timeslot_active_status(false);\n"
        "                    signal_callback_return_param.callback_action = MPSL_TIMESLOT_SIGNAL_ACTION_END;\n"
        "                    return &signal_callback_return_param;\n"
        "                }\n"
        + anchor,
    )
    swap(
        ts,
        "            // Set next trigger time to be the current + Timer expiry early",
        "            noirix44_grant_service();\n"
        "            // Rearm both compares.",
    )
    swap(
        ts,
        "            if (!m_sess_open) {\n"
        "                signal_callback_return_param.callback_action = MPSL_TIMESLOT_SIGNAL_ACTION_NONE;\n"
        "                p_ret_val = &signal_callback_return_param;\n"
        "                break;\n"
        "            }\n"
        "\n"
        "            if(nrf_timer_event_check(NRF_TIMER0, NRF_TIMER_EVENT_COMPARE0)) {",
        "            if (!m_sess_open) {\n"
        "                noirix44_quiet_timer();\n"
        "                set_timeslot_active_status(false);\n"
        "                signal_callback_return_param.callback_action = MPSL_TIMESLOT_SIGNAL_ACTION_END;\n"
        "                return &signal_callback_return_param;\n"
        "            }\n"
        "\n"
        "            if(nrf_timer_event_check(NRF_TIMER0, NRF_TIMER_EVENT_COMPARE0)) {",
    )

    # Serialize open/request on the MPSL worker (one outstanding grant).
    text = ts.read_text()
    start = text.index("static void mpsl_nonpreemptible_thread(void) {")
    end = text.index("void zmk_split_esb_timeslot_close_session(void)", start)
    worker = SESSION_INC.read_text()
    if not worker.endswith("\n"):
        worker += "\n"
    worker += (
        "\nstatic void mpsl_nonpreemptible_thread(void) {\n"
        "    enum mpsl_timeslot_call call;\n"
        "    for (;;) {\n"
        "        if (!k_msgq_get(&mpsl_api_msgq, &call, K_FOREVER)) noirix44_session_step(call);\n"
        "    }\n"
        "}\n\n"
    )
    text = text[:start] + worker + text[end:]
    # Only the public open/close calls flip the desired session state.
    i = text.index("    if (call == REQ_OPEN_SESSION)")
    j = text.index("    enum mpsl_timeslot_call api_call", i)
    text = text[:i] + text[j:]
    split = text.index("void zmk_split_esb_timeslot_close_session(void)")
    prefix, rest = text[:split], text[split:]
    old_open = "    schedule_request(REQ_OPEN_SESSION);\n    schedule_request(REQ_MAKE_REQUEST);"
    if rest.count(old_open) != 1 or rest.count("    schedule_request(REQ_CLOSE_SESSION);") != 1:
        raise ValueError("unexpected MPSL session lifecycle")
    rest = rest.replace(
        old_open,
        "    if (m_sess_open) return;\n    m_sess_open = true;\n    schedule_request(REQ_OPEN_SESSION);",
    )
    rest = rest.replace(
        "    schedule_request(REQ_CLOSE_SESSION);",
        "    m_sess_open = false;\n    schedule_request(REQ_CLOSE_SESSION);",
    )
    ts.write_text(prefix + rest)

    # 1 ms tick inside a grant: drain sends and retune without waiting for the
    # next extension.
    swap(
        ts,
        "static void set_timeslot_active_status(bool active) {",
        "/* TIMER0 belongs to us inside a grant. CC2 is the tick, CC3 reads the time. */\n"
        "static void noirix44_arm_tick(void) {\n"
        "    nrf_timer_event_clear(NRF_TIMER0, NRF_TIMER_EVENT_COMPARE2);\n"
        "    nrf_timer_task_trigger(NRF_TIMER0, NRF_TIMER_TASK_CAPTURE3);\n"
        "    nrf_timer_cc_set(NRF_TIMER0, NRF_TIMER_CC_CHANNEL2,\n"
        "                     nrf_timer_cc_get(NRF_TIMER0, NRF_TIMER_CC_CHANNEL3) + 1000);\n"
        "    nrf_timer_int_enable(NRF_TIMER0, NRF_TIMER_INT_COMPARE2_MASK);\n"
        "}\n"
        "static void noirix44_stop_tick(void) {\n"
        "    nrf_timer_int_disable(NRF_TIMER0, NRF_TIMER_INT_COMPARE2_MASK);\n"
        "    nrf_timer_event_clear(NRF_TIMER0, NRF_TIMER_EVENT_COMPARE2);\n"
        "}\n"
        "extern bool noirix44_slot_active(void);\n"
        "\n"
        "static void set_timeslot_active_status(bool active) {",
    )
    swap(
        ts,
        "            set_timeslot_active_status(true);",
        "            set_timeslot_active_status(true);\n            noirix44_arm_tick();",
    )
    swap(
        ts,
        '            // LOG_DBG("Signal TIMER0");',
        "            if (nrf_timer_event_check(NRF_TIMER0, NRF_TIMER_EVENT_COMPARE2)) {\n"
        "                noirix44_stop_tick();\n"
        "                if (m_sess_open && m_in_timeslot &&\n"
        "                    !nrf_timer_event_check(NRF_TIMER0, NRF_TIMER_EVENT_COMPARE0)) {\n"
        "                    if (noirix44_slot_active() && noirix44_grant_retune()) {\n"
        "                        /* Move to the new channel now, not at the next extension. */\n"
        "                        nrf_timer_int_disable(NRF_TIMER0, NRF_TIMER_INT_COMPARE0_MASK |\n"
        "                                                          NRF_TIMER_INT_COMPARE1_MASK);\n"
        "                        nrf_timer_event_clear(NRF_TIMER0, NRF_TIMER_EVENT_COMPARE1);\n"
        "                        set_timeslot_active_status(false);\n"
        "                        signal_callback_return_param.callback_action = MPSL_TIMESLOT_SIGNAL_ACTION_END;\n"
        "                        return &signal_callback_return_param;\n"
        "                    }\n"
        "                    noirix44_grant_service();\n"
        "                    noirix44_arm_tick();\n"
        "                }\n"
        "                if (!nrf_timer_event_check(NRF_TIMER0, NRF_TIMER_EVENT_COMPARE0) &&\n"
        "                    !nrf_timer_event_check(NRF_TIMER0, NRF_TIMER_EVENT_COMPARE1)) {\n"
        "                    signal_callback_return_param.callback_action = MPSL_TIMESLOT_SIGNAL_ACTION_NONE;\n"
        "                    return &signal_callback_return_param;\n"
        "                }\n"
        "            }",
    )
    anchor = "                nrf_timer_event_clear(NRF_TIMER0, NRF_TIMER_EVENT_COMPARE0);\n"
    swap(ts, anchor, anchor + "                noirix44_stop_tick();\n")
    swap(
        ts,
        "            noirix44_grant_service();\n            // Rearm both compares.",
        "            noirix44_grant_service();\n            noirix44_arm_tick();\n            // Rearm both compares.",
    )

    patch_sdk_esb(nrf_esb, ts)


def patch_sdk_esb(esb, ts):
    """Keep MPSL as the sole RADIO IRQ owner and preserve PRX replies."""
    sdk = esb.read_text()
    loop = (
        "while (!nrf_radio_event_check(NRF_RADIO, NRF_RADIO_EVENT_DISABLED)) {\n"
        "\t\t/* wait for register to settle */\n"
        "\t}"
    )
    if sdk.count(loop) != 3:
        raise ValueError("unexpected Nordic radio shutdown sequence")
    for fn, action in [
        ("static void clear_events_restart_rx(void)\n{", "return;"),
        ("void esb_disable(void)\n{", "break;"),
        ("int esb_stop_rx(void)\n{", "return -ETIMEDOUT;"),
    ]:
        i = sdk.index(loop, sdk.index(fn))
        sdk = (
            sdk[:i]
            + "/* Do not spin past the grant if DISABLED was consumed. */\n"
            + "    unsigned noirix44_budget = 2048;\n"
            + "    while (!nrf_radio_event_check(NRF_RADIO, NRF_RADIO_EVENT_DISABLED)) {\n"
            + "        if (!--noirix44_budget) {\n"
            + "            extern void noirix44_radio_timeout(void);\n"
            + "            noirix44_radio_timeout();\n"
            + "            " + action + "\n"
            + "        }\n"
            + "    }"
            + sdk[i + len(loop):]
        )

    def replace_once(old, new):
        nonlocal sdk
        if sdk.count(old) != 1:
            raise ValueError(f"Unexpected PRX source: {old[:60]!r}")
        sdk = sdk.replace(old, new, 1)

    replace_once(
        "static void initialize_fifos(void)",
        "#define NOIRIX44_REPLY_PIPES 2\n"
        "static struct esb_payload noirix44_pending[NOIRIX44_REPLY_PIPES];\n"
        "static bool noirix44_pending_valid[NOIRIX44_REPLY_PIPES];\n\n"
        "static void initialize_fifos(void)",
    )
    replace_once(
        "void esb_disable(void)\n{",
        "void esb_disable(void)\n{\n"
        "    if (esb_initialized && esb_cfg.mode == ESB_MODE_PRX) {\n"
        "        for (unsigned i = 0; i < NOIRIX44_REPLY_PIPES; i++) {\n"
        "            struct payload_wrap *next = ack_pl_wrap_pipe[i];\n"
        "            if (next && rx_pipe_info[i].ack_payload) next = next->p_next;\n"
        "            noirix44_pending_valid[i] = next != NULL;\n"
        "            if (next) noirix44_pending[i] = *next->p_payload;\n"
        "        }\n"
        "    }",
    )
    replace_once(
        "\tesb_initialized = true;",
        "    esb_initialized = true;\n"
        "    if (esb_cfg.mode == ESB_MODE_PRX) {\n"
        "        for (unsigned i = 0; i < NOIRIX44_REPLY_PIPES; i++) {\n"
        "            if (noirix44_pending_valid[i] && esb_write_payload(&noirix44_pending[i]) == 0)\n"
        "                noirix44_pending_valid[i] = false;\n"
        "        }\n"
        "    }",
    )
    esb.write_text(sdk)

    ts_text = ts.read_text()
    if (
        "void *__ptr__radio_dynamic_irq_handler = &radio_dynamic_irq_handler;" not in sdk
        or "MPSL_TIMESLOT_SIGNAL_RADIO:" not in ts_text
        or "radio_irq_handler(NULL);" not in ts_text
    ):
        raise ValueError("Missing MPSL to ESB interrupt forwarding")
    for operation, count in [
        ("ARM_IRQ_DIRECT_DYNAMIC_CONNECT", 1),
        ("irq_connect_dynamic", 1),
        ("irq_disable", 1),
        ("irq_enable", 3),
    ]:
        pattern = rf"(?m)^[ \t]*{operation}\(ESB_RADIO_IRQ_NUMBER\b[^;]*;\n"
        sdk, removed = re.subn(pattern, "", sdk)
        if removed != count:
            raise ValueError(f"Unexpected ESB RADIO {operation} count: {removed}")
    if ts_text.count("NVIC_DisableIRQ(RADIO_IRQn);") != 1:
        raise ValueError("Unexpected timeslot IRQ cleanup")
    remaining = [
        line.strip()
        for line in sdk.splitlines()
        if "ESB_RADIO_IRQ_NUMBER" in line or "RADIO_IRQn" in line
    ]
    if any(
        not line.startswith(("NVIC_ClearPendingIRQ(", "IRQ_DIRECT_CONNECT("))
        for line in remaining
    ):
        raise ValueError("Unexpected direct RADIO ownership in the SDK")
    for irq in ("ESB_EVT_IRQ_NUMBER", "ESB_TIMER_IRQ"):
        if f"irq_connect_dynamic({irq}," not in sdk:
            raise ValueError(f"Missing ESB interrupt: {irq}")
    if ts_text.count("radio_irq_handler(NULL);") != 1:
        raise ValueError("Unexpected RADIO dispatcher count")
    ts_text = ts_text.replace(
        "radio_irq_handler(NULL);",
        "extern void noirix44_radio_irq_seen(void); noirix44_radio_irq_seen(); radio_irq_handler(NULL);",
    )
    ts_text = ts_text.replace(
        "NVIC_DisableIRQ(RADIO_IRQn);", "/* MPSL retains RADIO for BLE. */"
    )
    esb.write_text(sdk)
    ts.write_text(ts_text)


def main(module, nrf):
    module = Path(module)
    nrf = Path(nrf)
    src = module / "src"
    fetch_timeslot(src)
    patch_module_glue(module)
    patch_module_sources(module)
    patch_timeslot(src / "timeslot.c", nrf / "subsys" / "esb" / "esb.c")
    print("patched ESB host coexistence in", module, "and", nrf)


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
