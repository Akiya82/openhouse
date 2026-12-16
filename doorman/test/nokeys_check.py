#!/usr/bin/env python3
"""Radios without link keys (AU_NO_KX=1 builds; the default 2026-12-11 to 0x6A00003D), on the real firmware in Unicorn:
a key stored by an older radio is left unused, any dongle's untagged update is taken, a key handed out isn't.
Needs unicorn and cryptography (auth_pentest.py's harness)."""
import os, pathlib, struct, sys, tempfile
sys.path.insert(0, str(pathlib.Path(__file__).parent))
import auth_pentest as ap


def run(d, fam):
    c = ap.FAM[fam]
    ka, kb = c['keys']
    key = os.urandom(16)
    w = list(struct.unpack('<4I', key))
    chk = 0x5AA5C33C ^ 7 ^ w[0] ^ w[1] ^ w[2] ^ w[3] ^ ap.Radio.BASE
    rec = struct.pack('<I16sIII', 7, key, ap.Radio.BASE, chk, 0x594B484F)
    r = ap.Radio(d, fam, flash={ka: rec, kb: rec})
    r.boot()
    ap.check(r.au_get('keyed') == 0, f'{fam}: a key in flash from an older radio: not used')
    ap.check(bytes(r.flash[ka:ka + 32])[4:20] == key, f'{fam}:   left in flash as it was')
    r.join(base=0x55667788)                                # another dongle
    ap.check(r.poll(ap.fr(ap.air('Y'))) and r.u8('stg_open') != 0, f'{fam}: another dongle, untagged update (Y): taken')
    r.set8('stg_open', 0)
    r.poll(ap.fr(ap.air('w', os.urandom(16))))
    r.tick(3)
    ap.check(r.au_get('keyed') == 0, f'{fam}: a key handed out: not taken')


def main():
    with tempfile.TemporaryDirectory() as t:
        d = ap.build(pathlib.Path(t), ('AU_NO_KX=1',))
        for fam in ('htc', 'valve'):
            run(d, fam)
    print('no-keys check: ' + ('all passed' if not ap.fails else f'{ap.fails} FAILED'))
    sys.exit(1 if ap.fails else 0)


if __name__ == '__main__':
    main()
