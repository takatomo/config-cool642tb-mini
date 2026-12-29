#!/usr/bin/env python3
"""Build and exercise the actual battery event paths generated for the right half."""
import argparse
from pathlib import Path
from subprocess import run
from tempfile import TemporaryDirectory

p = argparse.ArgumentParser()
p.add_argument("build", type=Path, help="Right-hand west build directory")
args = p.parse_args()
if not __debug__:
    raise SystemExit("Run without -O")
root = args.build / "personal-hid"
sender = (root / "split_ble.c").read_text()
reader = (root / "split_central.c").read_text()
path = Path(__file__).resolve().parents[2] / "src"
assert "split_battery.inc" in sender and "queue_split_battery" in sender
assert sender.count("queue_split_battery(conn, battery_level);") == 2
assert sender.count("queue_split_battery(conn, 0);") == 1
assert "ZMK_SPLIT_TRANSPORT_PERIPHERAL_EVENT_TYPE_BATTERY_EVENT" not in sender
start = sender.index("static uint8_t split_central_battery_level_notify_func(")
end = sender.index("static uint8_t split_central_battery_level_read_func(", start)
updates = sender[start:sender.index("\n}", end) + 2]
start = sender.index("static void split_central_disconnected(")
disconnect = sender[start:sender.index("\n}", start) + 2]
assert disconnect.index("queue_split_battery") < disconnect.index("release_peripheral_slot_for_conn")
start = reader.index("case ZMK_SPLIT_TRANSPORT_PERIPHERAL_EVENT_TYPE_BATTERY_EVENT:")
receive = reader[start:reader.index("\n    }", start) + 6]
assert receive.index("source >= ARRAY_SIZE(") < receive.index("peripheral_battery_levels[source]")
with TemporaryDirectory() as d:
    src = Path(d) / "generated.h"
    src.write_text(updates + "\n" + disconnect + """
static int receive_battery(uint8_t source, struct test_event ev) {
    switch (ev.type) {
    """ + receive + """
    default: return -ENOTSUP;
    }
}
""")
    test = Path(__file__).with_name("test_battery.c")
    for slots in ("1", "2"):
        exe = Path(d) / "test"
        run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter",
             "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
             "-DZMK_SPLIT_BLE_PERIPHERAL_COUNT=" + slots, "-I", d, "-I", str(path),
             str(test), "-o", str(exe)], check=True)
        run([exe], check=True)
