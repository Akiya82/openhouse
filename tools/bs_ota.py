#!/usr/bin/env python3
"""Over-the-air update of a 1.0 base station's Bluetooth chip (BCM20736, WICED Smart OTA).

usage: tools/bs_ota.py ADDRESS IMAGE.ota.bin     upload, verify, the chip reboots into it
       tools/bs_ota.py ADDRESS --probe           prepare + download(size) + abort: checks the
                                                 station takes an upload; nothing is written
Needs bleak (pip install bleak).

Protocol (WICED Smart SDK 2.2.3, Apps/ota_firmware_upgrade/ws_upgrade_ota.c):
  control point (write, notify/indicate): 1 prepare, 2 download + u32 LE size, 3 verify + u32 LE
  CRC-32 (zlib), 7 abort. Every command answers with a one-byte status notification (0 ok,
  9 continue, 3 verification failed, ...); the verify answer is an indication, and once it is
  confirmed the chip reboots into the new image.
  data (write): the image in 20-byte writes; the chip stores every 60 bytes to its EEPROM.

HTC's stock app (2.x) returns the upgrade code's result as the write's ATT status: a command it
took answers "Invalid Handle" (1), one it refused answers success, and enabling notifications
fails the same way although the station takes it. Without notifications the station still sends
the verify indication (BlueZ confirms it), and then it switches to the new image and reboots.
The image goes to the spare slot: until it verifies, the running app stays in place.
"""
import argparse, asyncio, sys, time, zlib

from bleak import BleakClient
from bleak.exc import BleakError

CONTROL = "e3dd50bf-f7a7-4e99-838e-570a086c666b"
DATA = "92e86c7a-d961-4091-b74f-2409e72efe36"
APP_INFO = "347f7608-2e2d-47eb-913b-75d4edc4de3b"
PREPARE, DOWNLOAD, VERIFY, ABORT = 1, 2, 3, 7
STATUS = {0: "ok", 1: "unsupported command", 2: "illegal state", 3: "verification failed", 4: "invalid image",
          5: "invalid image size", 6: "more data", 7: "invalid app id", 8: "invalid version", 9: "continue"}
CHUNK = 20


async def run(a):
    image = b""
    if not a.probe:
        image = open(a.image, "rb").read()
        if not image: sys.exit("empty image")
    statuses: asyncio.Queue = asyncio.Queue()

    def on_status(_, data: bytearray):
        if data and data[0] != 9: statuses.put_nowait(data[0])  # "continue" only paces unacked writes

    stock = False

    async def write(client, uuid, data):
        """True when the station took the write (stock: answered "Invalid Handle")."""
        try:
            await client.write_gatt_char(uuid, data, response=True)
            return not stock
        except BleakError as e:
            if stock and "Invalid Handle" in str(e): return True
            raise

    async def command(client, *payload, timeout=10.0):
        took = await write(client, CONTROL, bytes(payload))
        if stock:   # no status notifications: the write's answer is the result
            return 0 if took else 4
        try:
            s = await asyncio.wait_for(statuses.get(), timeout)
        except asyncio.TimeoutError:
            sys.exit(f"no answer to command {payload[0]}")
        return s

    async with BleakClient(a.address, timeout=20) as client:
        info = await client.read_gatt_char(APP_INFO)
        print(f"app info {info.hex(' ')} (app id 0x{info[0] | info[1] << 8:04X}, version {info[2]}.{info[3]})")
        stock = info[2] < 3
        try:
            await client.start_notify(CONTROL, on_status)
        except BleakError as e:
            if not stock: raise
            print("stock app: notifications refused as expected, going on without them")

        s = await command(client, PREPARE)
        print("prepare:", STATUS.get(s, s))
        if s: sys.exit(1)
        size = len(image) if image else 1024
        s = await command(client, DOWNLOAD, *size.to_bytes(4, "little"))
        print(f"download {size} bytes:", STATUS.get(s, s))
        if s or a.probe:
            if stock: await write(client, CONTROL, bytes([ABORT]))
            else: await command(client, ABORT)
            print("aborted, nothing written" if a.probe else "aborted")
            return 0 if s == 0 else 1

        t0 = time.time()
        for off in range(0, len(image), CHUNK):
            if not await write(client, DATA, image[off:off + CHUNK]):
                sys.exit(f"\nthe station refused the data at {off}: nothing was switched")
            if off % 1200 == 0:
                print(f"\r{off + CHUNK:6d}/{len(image)} bytes", end="", flush=True)
        print(f"\r{len(image):6d}/{len(image)} bytes in {time.time() - t0:.0f} s")

        crc = zlib.crc32(image) & 0xFFFFFFFF
        s = await command(client, VERIFY, *crc.to_bytes(4, "little"), timeout=30)
        print(f"verify crc {crc:08X}:", STATUS.get(s, s))
        if s: return 1
        if stock:
            # a matching CRC: indication, then a reboot (the link drops); a wrong one: nothing
            for _ in range(100):
                if not client.is_connected: break
                await asyncio.sleep(0.1)
            if client.is_connected:
                print("the station didn't switch to the new image: the running app stays")
                return 1
        print("verified: the chip reboots into the new image")
        await asyncio.sleep(2)
    return 0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("address")
    ap.add_argument("image", nargs="?")
    ap.add_argument("--probe", action="store_true")
    a = ap.parse_args()
    if not a.probe and not a.image: ap.error("an image or --probe")
    try:
        return asyncio.run(run(a))
    except KeyboardInterrupt:
        return 130


if __name__ == "__main__":
    sys.exit(main())
