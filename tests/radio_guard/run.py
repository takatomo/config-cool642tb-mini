#!/usr/bin/env python3
"""Compile the firmware source against host doubles. No USB access."""
from pathlib import Path
import re
import subprocess
import tempfile

here = Path(__file__).resolve().parent
src = here.parents[1] / "src"
with tempfile.TemporaryDirectory() as d:
    base = Path(d)
    for name in re.findall(r"^#include <((?:zephyr|hal|zmk)/[^>]+)>",
                           (src / "radio_guard.c").read_text() + (src / "rail_trace.c").read_text(), re.M):
        header = base / name
        header.parent.mkdir(parents=True, exist_ok=True)
        header.touch()
    exe = base / "check"
    subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter",
                    "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-I", d,
                    "-I", str(src), str(here / "test_radio.c"), "-o", str(exe)], check=True)
    for scenario in range(6):
        subprocess.run([str(exe), str(scenario)], check=True)
    subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter",
                    "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-I", d,
                    "-I", str(src), str(here / "test_rail.c"), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
    print("Radio guard OK: 6 clock/boot scenarios, USB removal, link roles, first fault, "
          "ring wrap, invalid requests and truncated responses")
