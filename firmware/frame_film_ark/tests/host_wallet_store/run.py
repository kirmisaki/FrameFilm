#!/usr/bin/env python3
"""Compile the wallet store with real host file I/O and injectable failures."""

import os
from pathlib import Path
import shutil
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
ARK = HERE.parents[1]


def main():
    compiler = os.environ.get("CC") or shutil.which("cc") or shutil.which("clang")
    if compiler is None:
        raise SystemExit("Set CC to a C compiler or install clang.")
    with tempfile.TemporaryDirectory(prefix="framefilm-wallet-") as directory:
        work = Path(directory)
        # The harness supplies the ESP APIs and substitutes paths and I/O calls.
        for name in ("driver/gpio.h", "driver/spi_master.h", "sys_cfg.h", "esp_err.h",
                     "esp_heap_caps.h", "sys_log.h", "sys/unistd.h"):
            stub = work / name
            stub.parent.mkdir(parents=True, exist_ok=True)
            stub.touch()
        binary = work / ("wallet.exe" if os.name == "nt" else "wallet")
        subprocess.run([
            compiler, "-std=c11", "-Wall", "-Wextra", "-Werror",
            "-I", str(work),
            "-I", str(ARK / "components/film_app/apps/wallet"),
            "-I", str(ARK / "components/film_hal/inc"),
            str(HERE / "test_wallet_store.c"), "-o", str(binary),
        ], cwd=work, check=True)
        subprocess.run([str(binary)], cwd=work, check=True)


if __name__ == "__main__":
    main()
