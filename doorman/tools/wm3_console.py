#!/usr/bin/env python3
"""Index controller console (feature 0x21) over the air.

  wm3_console.py [--via doorman|watchman] [--slot N] [LINE...]

doorman: a controller on our radio firmware, through a doorman dongle (slot N).
watchman: a controller on stock firmware, through a Vive receiver (28de:2101).
With no LINE, reads lines from stdin. 'sleep:S' waits S seconds.
"""
import argparse, sys, time
from pathlib import Path


class DoormanConsole:
    def __init__(self, slot):
        sys.path.insert(0, str(Path(__file__).resolve().parent))
        from doorman_link import Dongle
        self.d = Dongle().__enter__()
        self.slot, self.tag = slot, 1
        self.d.cmd(0x20, b'\x01')

    def close(self):
        self.d.cmd(0x20, b'\x01')
        self.d.__exit__(None, None, None)

    def read(self, fid, wait=0.5):
        t = self.tag; self.tag = t % 250 + 1
        for _ in range(30):
            try: self.d.send(self.slot, bytes([0xC5, t, fid])); break
            except IOError: time.sleep(0.1)
        t0 = time.time()
        while time.time() - t0 < wait:
            for s, f in self.d.frames(raw=True, timeout_ms=20):
                if s == self.slot and len(f) >= 2 and f[0] == 0xC4 and f[1] == t: return f[2:]
        return None

    def log(self):
        out = b''
        for _ in range(400):
            r = self.read(0x21)
            if not r or len(r) < 2 or r[1] == 0: break
            out += r[2:2 + r[1]] if r[1] <= len(r) - 2 else r[1:]
        return out.decode('latin-1')

    def cmd(self, line, wait=0.8):
        self.log()
        c = (line + '\r').encode()
        self.d.send(self.slot, b'P' + bytes([0x21, 0, len(c)]) + c)
        time.sleep(wait)
        return self.log()


class WatchmanConsole:
    # The receiver answers EPIPE while busy; retry.
    def __init__(self):
        import hid
        self.h = hid.Device(path=hid.enumerate(0x28de, 0x2101)[0]['path'])

    def close(self):
        self.h.close()

    def get(self, i, tries=60):
        for _ in range(tries):
            try: return bytes(self.h.get_feature_report(i, 64))
            except Exception: time.sleep(0.01)
        return None

    def set(self, b, tries=60):
        for _ in range(tries):
            try: self.h.send_feature_report(b + bytes(64 - len(b))); return True
            except Exception: time.sleep(0.01)
        return False

    def log(self):
        out = b''
        for _ in range(400):
            r = self.get(0x21)
            if not r or r[2] == 0: break
            out += r[3:3 + r[2]]
        return out.decode('latin-1')

    def cmd(self, line, wait=1.0):
        self.log()
        c = (line + '\r').encode()
        self.set(bytes([0x21, 0, len(c)]) + c)
        time.sleep(wait)
        return self.log()


def open_console(via, slot=1):
    return DoormanConsole(slot) if via == 'doorman' else WatchmanConsole()


def add_args(ap):
    ap.add_argument('--via', choices=('doorman', 'watchman'), default='doorman')
    ap.add_argument('--slot', type=int, default=1)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    add_args(ap)
    ap.add_argument('lines', nargs='*')
    a = ap.parse_args()
    con = open_console(a.via, a.slot)
    try:
        def run(c):
            if c.startswith('sleep:'): time.sleep(float(c[6:])); return
            print(con.cmd(c, 1.5), end='', flush=True)
        if a.lines:
            for c in a.lines: run(c)
        else:
            for c in sys.stdin:
                if c.strip(): run(c.strip())
    finally:
        con.close()


if __name__ == '__main__':
    main()
