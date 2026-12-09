#!/usr/bin/env python3
"""Compile and run the wallet NDEF codec tests."""

import os
from pathlib import Path
import shutil
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
WALLET = HERE.parents[1] / "components/film_app/apps/wallet"


def main():
    compiler = os.environ.get("CC") or shutil.which("cc") or shutil.which("clang")
    if compiler is None:
        raise SystemExit("Set CC to a C compiler or install clang.")
    with tempfile.TemporaryDirectory(prefix="framefilm-wallet-ndef-") as directory:
        binary = Path(directory) / ("wallet.exe" if os.name == "nt" else "wallet")
        subprocess.run([
            compiler, "-std=c11", "-Wall", "-Wextra", "-Werror",
            "-I", str(WALLET), str(WALLET / "wallet_ndef.c"),
            str(HERE / "test_wallet_ndef.c"), "-o", str(binary),
        ], check=True)
        subprocess.run([str(binary)], check=True)


if __name__ == "__main__":
    main()
