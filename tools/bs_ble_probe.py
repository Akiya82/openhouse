#!/usr/bin/env python3
"""Lists 1.0 base stations over Bluetooth and dumps their GATT services (read-only).

usage: tools/bs_ble_probe.py [--scan SECONDS] [--all] [ADDRESS ...]
  no address: scans and probes every station found ("HTC BS ..." names; --all: every device)
Needs bleak (pip install bleak). Nothing is written to the stations.
"""
import argparse, asyncio, json, sys

from bleak import BleakClient, BleakScanner


def is_station(name):
    return bool(name) and name.upper().startswith(("HTC BS", "LHB-"))


def show(value):
    text = value.decode("utf-8", "replace") if all(32 <= b < 127 for b in value) else ""
    return value.hex(" ") + (f'  "{text}"' if text else "")


async def probe(address, name, out):
    print(f"\n== {name or '?'} {address}")
    entry = {"address": address, "name": name, "services": []}
    try:
        async with BleakClient(address, timeout=20) as client:
            for svc in client.services:
                print(f"service {svc.uuid}  {svc.description}")
                s = {"uuid": svc.uuid, "description": svc.description, "characteristics": []}
                for ch in svc.characteristics:
                    c = {"uuid": ch.uuid, "handle": ch.handle, "properties": ch.properties, "description": ch.description}
                    line = f"  char {ch.uuid} h=0x{ch.handle:04x} [{','.join(ch.properties)}] {ch.description}"
                    if "read" in ch.properties:
                        try:
                            v = await client.read_gatt_char(ch)
                            c["value"] = v.hex()
                            line += f"\n      = {show(v)}"
                        except Exception as e:
                            line += f"\n      read failed: {e}"
                    print(line)
                    for d in ch.descriptors:
                        try:
                            v = await client.read_gatt_descriptor(d.handle)
                            print(f"      desc {d.uuid} = {show(v)}")
                        except Exception:
                            print(f"      desc {d.uuid}")
                    s["characteristics"].append(c)
                entry["services"].append(s)
    except Exception as e:
        print(f"  connect failed: {e}")
        entry["error"] = str(e)
    out.append(entry)


async def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("addresses", nargs="*")
    ap.add_argument("--scan", type=float, default=10)
    ap.add_argument("--all", action="store_true")
    ap.add_argument("--json", default="bs_ble_probe.json")
    a = ap.parse_args()

    targets = [(addr, None) for addr in a.addresses]
    if not targets:
        print(f"scanning {a.scan:.0f} s ...")
        found = await BleakScanner.discover(timeout=a.scan, return_adv=True)
        for dev, adv in found.values():
            name = adv.local_name or dev.name
            mark = is_station(name)
            if mark or a.all:
                print(f"{dev.address}  rssi {adv.rssi:4d}  {name}")
                if adv.manufacturer_data:
                    for k, v in adv.manufacturer_data.items(): print(f"    manufacturer 0x{k:04x}: {v.hex(' ')}")
                if adv.service_uuids: print(f"    services: {', '.join(adv.service_uuids)}")
                if adv.service_data:
                    for k, v in adv.service_data.items(): print(f"    service data {k}: {v.hex(' ')}")
            if mark: targets.append((dev.address, name))
        if not targets:
            print("no base stations found (try --all)")
            return 1

    out = []
    for addr, name in targets:
        await probe(addr, name, out)
    with open(a.json, "w") as f: json.dump(out, f, indent=1)
    print(f"\nsaved {a.json}")
    return 0


if __name__ == "__main__":
    sys.exit(asyncio.run(main()))
