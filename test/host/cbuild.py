"""Compile and run the ESP-IDF-free firmware C tests on the host.

Every C test runs with warnings as errors and with AddressSanitizer and
UndefinedBehaviorSanitizer on, so a memory error or undefined behavior fails
the test instead of passing quietly. Set CAMBOT_HOST_SANITIZE=0 to build
without the sanitizers (for a compiler that lacks them), and CC to pick the
compiler.
"""

from __future__ import annotations

import os
import subprocess
from pathlib import Path

WARNINGS = ["-std=c11", "-Wall", "-Wextra", "-Werror", "-g"]
SANITIZE = ["-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-fno-omit-frame-pointer"]


def build_and_run(tmp_path: Path, name: str, sources: list[str], includes: list[str]) -> None:
    flags = list(WARNINGS)
    if os.environ.get("CAMBOT_HOST_SANITIZE", "1") != "0":
        flags += SANITIZE
    binary = tmp_path / name
    cmd = [os.environ.get("CC", "cc"), *flags]
    for include in includes:
        cmd += ["-I", include]
    cmd += ["-o", str(binary), *sources]
    subprocess.check_call(cmd)
    env = dict(os.environ)
    env.setdefault("ASAN_OPTIONS", "detect_leaks=1:abort_on_error=1")
    env.setdefault("UBSAN_OPTIONS", "print_stacktrace=1:halt_on_error=1")
    if os.uname().sysname == "Darwin":
        # Apple clang's AddressSanitizer does not support leak detection.
        env["ASAN_OPTIONS"] = env["ASAN_OPTIONS"].replace("detect_leaks=1", "detect_leaks=0")
    subprocess.check_call([str(binary)], env=env)
