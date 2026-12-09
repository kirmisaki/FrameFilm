#!/usr/bin/env python3
"""Exercise physical NTAG write ordering against a simulated RF tag."""

import os
from pathlib import Path
import shutil
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
ARK = HERE.parents[1]
WALLET = ARK / "components/film_app/apps/wallet"


def main():
    compiler = os.environ.get("CC") or shutil.which("cc") or shutil.which("clang")
    if compiler is None:
        raise SystemExit("Set CC to a C compiler or install clang.")
    with tempfile.TemporaryDirectory(prefix="framefilm-ntag-writer-") as directory:
        work = Path(directory)
        for name in ("driver/gpio.h", "driver/spi_master.h", "sys_cfg.h"):
            stub = work / name
            stub.parent.mkdir(parents=True, exist_ok=True)
            stub.touch()
        (work / "esp_err.h").write_text("typedef int esp_err_t;\n#define ESP_OK 0\n")
        binary = work / ("ntag.exe" if os.name == "nt" else "ntag")
        subprocess.run([
            compiler, "-std=c11", "-Wall", "-Wextra", "-Werror",
            "-I", str(work), "-I", str(WALLET),
            "-I", str(ARK / "components/film_hal/inc"),
            str(WALLET / "wallet_ndef.c"), str(WALLET / "wallet_ntag_writer.c"),
            str(HERE / "test_wallet_ntag_writer.c"), "-o", str(binary),
        ], check=True)
        subprocess.run([str(binary)], check=True)


if __name__ == "__main__":
    main()
