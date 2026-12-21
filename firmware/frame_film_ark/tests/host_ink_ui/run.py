#!/usr/bin/env python3
"""Host checks for frame_film_ark pure-C UI modules (no ESP-IDF / LVGL needed).

Compiles ui_theme.c, ui_draw8.c, ui_ink_text.c, ui_ink_text_data.c, ui_bg.c,
ui_boot_bear.c (boot mascot RLE) and
test_ink_ui.c with the host C compiler (CC, default cc), runs the pixel/encoding
assertions, and cross-checks ui_theme's 64-entry palette against
tools/ForFilm/js/convert.js CF_PALETTE_FAST.

Run: python3 firmware/frame_film_ark/tests/host_ink_ui/run.py
"""
from pathlib import Path
import os
import re
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[3]
COMP = ROOT / "firmware/frame_film_ark/components"
CONVERT_JS = ROOT / "tools/ForFilm/js/convert.js"
SOURCES = [
    COMP / "film_ui/src/ui_theme.c",
    COMP / "film_ui/src/ui_draw8.c",
    COMP / "film_ui/src/ui_ink_text.c",
    COMP / "film_ui/src/ui_ink_text_data.c",
    COMP / "film_ui/src/ui_bg.c",
    COMP / "film_ui/src/ui_boot_bear.c",
    HERE / "test_ink_ui.c",
]
INCLUDES = [
    COMP / "film_ui/inc",
    COMP / "film_hal/inc",
]


def expected_palette() -> list[tuple[int, int, int]]:
    text = CONVERT_JS.read_text(encoding="utf-8")
    match = re.search(r"var\s+CF_PALETTE_FAST\s*=\s*\[(.*?)\];", text, re.S)
    if match is None:
        raise RuntimeError("CF_PALETTE_FAST not found in convert.js")
    entries = re.findall(r"\[\s*(\d+)\s*,\s*(\d+)\s*,\s*(\d+)\s*\]", match.group(1))
    palette = [(int(r), int(g), int(b)) for r, g, b in entries]
    if len(palette) != 64:
        raise RuntimeError(f"CF_PALETTE_FAST has {len(palette)} entries, expected 64")
    return palette


def main() -> None:
    compiler = os.environ.get("CC", "cc")
    with tempfile.TemporaryDirectory(prefix="framefilm-ink-ui-") as directory:
        binary = Path(directory) / "test_ink_ui"
        cmd = [compiler, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror"]
        for include in INCLUDES:
            cmd += ["-I", str(include)]
        cmd += [str(source) for source in SOURCES]
        cmd += ["-o", str(binary), "-lm"]
        subprocess.run(cmd, check=True)
        subprocess.run([str(binary)], check=True)

        dump = subprocess.run([str(binary), "--dump-palette"], check=True,
                              capture_output=True, text=True).stdout.splitlines()
        got = {}
        for line in dump:
            index, rgb = line.split()
            got[int(index)] = (int(rgb[0:2], 16), int(rgb[2:4], 16), int(rgb[4:6], 16))
        want = expected_palette()
        for index, rgb in enumerate(want):
            if got.get(index) != rgb:
                raise SystemExit(f"palette[{index}] ui_theme={got.get(index)} convert.js={rgb}")
        print("host_ink_ui: palette matches convert.js CF_PALETTE_FAST (64 entries)")


if __name__ == "__main__":
    main()
