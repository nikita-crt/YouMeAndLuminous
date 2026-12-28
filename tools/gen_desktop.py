#!/usr/bin/env python3
"""Generate a .desktop file from a LuminousCore games/<slug>.json config."""

from __future__ import annotations

import json
import sys
from pathlib import Path

from setup_base import render_desktop_entry


def main(argv: list[str]) -> int:
    if len(argv) < 2 or len(argv) > 3:
        print("usage: gen_desktop.py <game.json> [out.desktop]", file=sys.stderr)
        return 2
    cfg = json.loads(Path(argv[1]).read_text(encoding="utf-8"))
    content = render_desktop_entry(cfg)
    if len(argv) == 3:
        Path(argv[2]).write_text(content, encoding="utf-8")
    else:
        sys.stdout.write(content)
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
