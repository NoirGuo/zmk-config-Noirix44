#!/usr/bin/env python3
"""Patch damex/zmk-feature-split-esb so a peripheral can switch its ESB target
base address at runtime (Noirix44 right half: dongle <-> standalone left-host).

Run after `west update`, before building:
    python3 scripts/patch_esb_module.py dependencies/zmk-feature-split-esb
"""
from pathlib import Path
import sys

RETARGET_FN = r"""
#if !defined(CONFIG_ZMK_SPLIT_ROLE_CENTRAL)
/* Noirix44: switch the peripheral target base address at runtime and restart
 * the link on the new address. Keeps everything else in the hop engine. */
int esb_link_retarget_base(const uint8_t addr[4]) {
    if (atomic_get(&link_ready) == 0) {
        return -EAGAIN;
    }
    (void)esb_link_set_enabled(false);
    memcpy(base_address, addr, sizeof(base_address));
    int acquire_error = esb_link_hfclk_acquire();
    if (acquire_error) {
        return acquire_error;
    }
    int setup_error = esb_link_radio_setup();
    if (setup_error) {
        return setup_error;
    }
    hop_start();
    return 0;
}
#endif
"""

RETARGET_PROTOTYPE = """/* Noirix44: retarget the link to another base address at runtime. */
int esb_link_retarget_base(const uint8_t addr[4]);
"""


def replace_once(path, old, new):
    text = path.read_text()
    if new in text:
        return
    if text.count(old) != 1:
        raise ValueError(f"{path}: anchor not found exactly once: {old[:70]!r}")
    path.write_text(text.replace(old, new, 1))


def main(module):
    module = Path(module)
    esb_link = module / "src" / "esb_link.c"
    esb_link_h = module / "src" / "esb_link.h"
    replace_once(
        esb_link,
        "#include <zephyr/kernel.h>\n",
        "#include <zephyr/kernel.h>\n#include <string.h>\n",
    )
    replace_once(
        esb_link_h,
        "#if !defined(CONFIG_ZMK_SPLIT_ROLE_CENTRAL)\n",
        "#if !defined(CONFIG_ZMK_SPLIT_ROLE_CENTRAL)\n" + RETARGET_PROTOTYPE,
    )
    replace_once(
        esb_link,
        "static const uint8_t base_address[] = DT_INST_PROP(0, base_address);",
        "static const uint8_t default_base_address[] = DT_INST_PROP(0, base_address);\n"
        "static uint8_t base_address[4] = DT_INST_PROP(0, base_address);",
    )
    replace_once(
        esb_link,
        "    rx_callback = callback;\n",
        "    rx_callback = callback;\n"
        "    memcpy(base_address, default_base_address, sizeof(base_address));\n",
    )
    text = esb_link.read_text()
    if "esb_link_retarget_base" not in text:
        esb_link.write_text(text + RETARGET_FN)
    print("patched", esb_link)


if __name__ == "__main__":
    main(sys.argv[1])
