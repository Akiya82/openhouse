#!/usr/bin/env python3
"""Puts ShayBox's Lighthouse library (BLE channel changes, apps/openhouse-overlay/base_channels.cpp)
into a package: scripts/fetch-lighthouse-ble.py linux|windows OUT_DIR
Pinned to a release and checked against its SHA-256; kept in ~/.cache/openhouse once downloaded.
LIGHTHOUSE_BLE_DIR=DIR: the library built from source instead (CI's lighthouse-ble job), taken as it is.
Its licenses (MIT, and its main dependencies') are in third_party/lighthouse-ble."""
import hashlib
import os
from pathlib import Path
import shutil
import sys
import urllib.request

TAG = '2.2.0'
FILES = {
    'linux': ('liblighthouse-x86_64-unknown-linux-gnu.so', 'liblighthouse.so',
              '784e0efc8f4b9504e113fa43539b574e5e614e59a37e67bda8f91cc6a6f694f3'),
    'windows': ('lighthouse-x86_64-pc-windows-msvc.dll', 'lighthouse.dll',
                '9038812eccd9649a26e40aab78aecac9c8e8cfd380f4f6294fa5efe628114b31'),
}
asset, name, sha = FILES[sys.argv[1]]
out = Path(sys.argv[2])
built = os.environ.get('LIGHTHOUSE_BLE_DIR')
if built:
    out.mkdir(parents=True, exist_ok=True)
    shutil.copy2(Path(built) / name, out / name)
    print(out / name)
    sys.exit(0)
cache = Path.home() / '.cache/openhouse' / f'lighthouse-{TAG}-{asset}'
if not cache.is_file() or hashlib.sha256(cache.read_bytes()).hexdigest() != sha:
    cache.parent.mkdir(parents=True, exist_ok=True)
    url = f'https://github.com/ShayBox/Lighthouse/releases/download/{TAG}/{asset}'
    with urllib.request.urlopen(url, timeout=60) as r:
        data = r.read()
    if hashlib.sha256(data).hexdigest() != sha:
        sys.exit(f'{asset}: SHA-256 mismatch')
    cache.write_bytes(data)
out.mkdir(parents=True, exist_ok=True)
shutil.copy2(cache, out / name)
print(out / name)
