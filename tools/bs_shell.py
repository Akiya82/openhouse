#!/usr/bin/env python3
"""Talks to a 1.0 base station running the openhouse Bluetooth app (bluetooth_firmware/).

usage: tools/bs_shell.py ADDRESS status        what the app found (UART pads, serial, standby)
       tools/bs_shell.py ADDRESS on|sleep      the stock power command (any id works)
       tools/bs_shell.py ADDRESS shell         lines typed go to the main MCU's console, its
                                               answers come back (lhbs: "param get sys.uptime")
Needs bleak (pip install bleak).
"""
import asyncio, struct, sys

from bleak import BleakClient

POWER = "0000cb01-0000-1000-8000-00805f9b34fb"
STATUS = "5a2eb06f-1d8c-452a-8f70-4f480f5e0002"
SHELL = "5a2eb06f-1d8c-452a-8f70-4f480f5e0003"
APP_INFO = "347f7608-2e2d-47eb-913b-75d4edc4de3b"


def show_status(v):
    major, minor, found, rx, tx, standby, want, sweeps = v[:8]
    serial = struct.unpack("<I", bytes(v[8:12]))[0]
    print(f"app {major}.{minor}")
    print(f"main MCU UART: {'P%d rx / P%d tx' % (rx, tx) if found else 'not found yet (%d sweeps)' % sweeps}")
    print(f"serial: {serial:08X}" if serial else "serial: unknown")
    print("standby:", {0: "no", 1: "yes"}.get(standby, "unknown"), "| last command:", {0: "on", 1: "sleep"}.get(want, "none"))
    if v[12]: print(f"TX pads held high by something else (left alone): mask 0x{v[12]:02x}")


async def main():
    if len(sys.argv) < 3: sys.exit(__doc__)
    addr, cmd = sys.argv[1], sys.argv[2]
    async with BleakClient(addr, timeout=20) as c:
        info = await c.read_gatt_char(APP_INFO)
        if cmd in ("on", "sleep"):
            pkt = bytes([0x12, 0x00 if cmd == "on" else 0x02]) + (b"\x00\x00" if cmd == "on" else b"\x00\x01") + bytes(16)
            await c.write_gatt_char(POWER, pkt, response=False)
            print("sent", cmd)
            await asyncio.sleep(1)
            return
        if info[2] < 3:
            sys.exit(f"stock app {info[2]}.{info[3]}: no openhouse service")
        if cmd == "status":
            show_status(await c.read_gatt_char(STATUS))
        elif cmd == "shell":
            await c.start_notify(SHELL, lambda _, d: print(d.decode("ascii", "replace"), end="", flush=True))
            loop = asyncio.get_running_loop()
            print("connected; Ctrl+D to quit")
            while True:
                text = await loop.run_in_executor(None, sys.stdin.readline)
                if not text: break
                data = (text.rstrip("\n") + "\r\n").encode()
                for i in range(0, len(data), 20):
                    await c.write_gatt_char(SHELL, data[i:i + 20], response=True)
                await asyncio.sleep(0.3)
            await asyncio.sleep(3)   # let the last output arrive (~1.3 KB/s)
        else:
            sys.exit(__doc__)


if __name__ == "__main__":
    asyncio.run(main())
