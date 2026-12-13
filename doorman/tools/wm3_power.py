#!/usr/bin/env python3
"""Index controller average current over the air (its fuel gauge, via the console).

  wm3_power.py [--via doorman|watchman] [--slot N] [SECS]

Samples every 1.5 s for SECS (default 40) and prints the mean. On USB the
controller reads 0 mA, so run it on battery.
"""
import argparse, re, sys, time
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parent))
from wm3_console import add_args, open_console

CUR_RE = re.compile(r'average current:\s*(-?\d+)')


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    add_args(ap)
    ap.add_argument('secs', nargs='?', type=float, default=40)
    a = ap.parse_args()
    con = open_console(a.via, a.slot)
    vals, t0 = [], time.time()
    try:
        while time.time() - t0 < a.secs:
            o = con.cmd('battery')
            m = CUR_RE.search(o)
            v = re.search(r'voltage:\s*(\d+)', o)
            if m:
                vals.append(-int(m.group(1)))
                print(f'{time.time() - t0:5.1f}s {vals[-1]} mA {v.group(1) + " mV" if v else ""}', flush=True)
            time.sleep(1.5)
    finally:
        con.close()
    print(f'mean {sum(vals) / max(1, len(vals)):.1f} mA, n {len(vals)}')


if __name__ == '__main__':
    main()
