#!/usr/bin/env python3
"""The radio learns the gap between its polls across missed ones (radio-fw main.c handle_poll), on the real firmware
in Unicorn: a cycle that got shorter while the receiver slept must be learned at the next poll heard, or the radio
sleeps through every other poll (radio 0x6A000039). Needs unicorn (auth_pentest.py's harness)."""
import pathlib, struct, sys, tempfile
sys.path.insert(0, str(pathlib.Path(__file__).parent))
import auth_pentest as ap


def run(d, fam):
    r = ap.Radio(d, fam)
    r.boot()
    r.join()

    def poll(cycle, t_us):
        r.uc.mem_write(r.elf.sym('t_addr'), struct.pack('<I', t_us))   # when its ADDRESS came (the ISR's capture)
        flags = ap.F_DSEQ if r.u8('last_dseq') else 0                   # the same batch: no downlink
        r.uc.mem_write(ap.SCRATCH, bytes([ap.POLL, r.slot, flags, cycle, 0xFF, 0xFF, 40, 250]))
        r.call('handle_poll', ap.SCRATCH, 8)
        return struct.unpack('<I', r.uc.mem_read(r.elf.sym('poll_gap_min'), 4))[0]

    poll(1, 100_000)
    ap.check(poll(2, 103_000) == 3000, f'{fam}: two polls in a row, 3 ms apart: gap 3000 us')
    poll(3, 106_000)
    # The cycle drops to 2 ms; poll 4 comes while the receiver sleeps, poll 5 is the next one heard.
    ap.check(poll(5, 110_000) == 2000, f'{fam}: a poll missed, then 4 ms for two cycles: gap 2000 us')
    ap.check(poll(6, 112_000) == 2002, f'{fam}:   the next poll keeps it (creeping back up 2 us a poll)')
    ap.check(poll(16, 132_000) == 2002, f'{fam}: 10 cycles missed: not measured')


def main():
    with tempfile.TemporaryDirectory() as t:
        d = ap.build(pathlib.Path(t))
        for fam in ('htc', 'valve'):
            run(d, fam)
    print('poll gap check: ' + ('all passed' if not ap.fails else f'{ap.fails} FAILED'))
    sys.exit(1 if ap.fails else 0)


if __name__ == '__main__':
    main()
