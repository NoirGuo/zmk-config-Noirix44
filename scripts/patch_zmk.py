#!/usr/bin/env python3
"""Patch cormoran/zmk so the left-half dual images can intercept matrix events
for the mode-switch chord (first row, 1st + 6th key, held 2 s).

Run after `west update`, before building:
    python3 scripts/patch_zmk.py dependencies/zmk/app
"""
from pathlib import Path
import sys

HOOK = """
#if IS_ENABLED(CONFIG_NOIRIX44_DUAL_MODE)
        {
            extern bool noirix44_dual_matrix_event(uint32_t row, uint32_t col, bool pressed);
            if (noirix44_dual_matrix_event(ev.row, ev.column, pressed)) {
                continue;
            }
        }
#endif /* NOIRIX44_DUAL_MODE */"""


def replace_once(path, old, new, marker):
    text = path.read_text()
    if marker in text:
        return
    if text.count(old) != 1:
        raise ValueError(f"{path}: anchor not found exactly once: {old!r}")
    path.write_text(text.replace(old, new, 1))


def main(app):
    app = Path(app)
    pl = app / "src" / "physical_layouts.c"
    anchor = "        bool pressed = (ev.state == ZMK_KSCAN_EVENT_STATE_PRESSED);"
    replace_once(pl, anchor, anchor + "\n" + HOOK.lstrip("\n"), "noirix44_dual_matrix_event")
    print("patched", pl)


if __name__ == "__main__":
    main(sys.argv[1])
