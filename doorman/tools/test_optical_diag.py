#!/usr/bin/env python3
"""Verify the optical diagnostic reply against the real nRF52 code in the SPI emulator."""
from pathlib import Path
import struct
import sys

from unicorn import UC_HOOK_MEM_READ

from radio_emu import Air, Radio, check, syms


RNG_VALUE_READY = 0x4000D100
RNG_VALUE = 0x4000D508


def emulate_rng(radio):
    # The firmware fills its link nonce pool in the main loop, even without a paired dongle.
    # This fixture checks optical counters, so a ready event and a fixed byte suffice.
    def provide_byte(_mu, _access, _address, _size, _value, _data):
        radio.w32(RNG_VALUE_READY, 1)

    radio.w32(RNG_VALUE, 0x42)
    radio.mu.hook_add(UC_HOOK_MEM_READ, provide_byte, begin=RNG_VALUE_READY, end=RNG_VALUE_READY)


def counters(air):
    reply = air.req(b'\xf0O\x6b')
    check('versioned optical diagnostic reply', reply is not None and
          len(reply) == 41 and reply[:4] == b'\xf0O\x01\x6b')
    return struct.unpack_from('<9I', reply, 5)


def clock_feature(radio, feature):
    for _ in range(8):
        if radio.xfer(b'\x00') == feature:
            radio.run()
            return
    check(f'LPC clocked {feature.hex()}', False)


def main():
    if len(sys.argv) != 3 or sys.argv[1] != '--idx':
        sys.exit(f'Usage: {sys.argv[0]} --idx path/to/radio.bin')
    image = Path(sys.argv[2])
    radio = Radio(image.read_bytes())
    emulate_rng(radio)
    radio.run()
    air = Air(radio, syms(image.with_name('radio.elf')))
    check('optical counters start at zero', counters(air) == (0,) * 9)

    mode, verbosity = b'P\x04\x01', b'P\x07\x03'
    air.req(mode)
    air.req(verbosity)
    check('air receipt and SPI queueing do not imply SPI transfer',
          counters(air) == (1, 1, 0, 1, 1, 0, 0, 0, 0))
    clock_feature(radio, mode)
    clock_feature(radio, verbosity)
    check('SPI transfer counted after all bytes are clocked',
          counters(air) == (1, 1, 1, 1, 1, 1, 0, 0, 0))

    radio.xfer(b'q' + bytes(8))
    radio.xfer(b's' + bytes(8))
    radio.run()
    check('optics reach the radio even before its link allows forwarding',
          counters(air) == (1, 1, 1, 1, 1, 1, 1, 1, 0))

    radio.mu.mem_write(air.s['link_up'], b'\x01')
    radio.xfer(b's' + bytes(8))
    radio.run()
    check('LH2 path admits a frame when the radio is linked',
          counters(air) == (1, 1, 1, 1, 1, 1, 1, 2, 1))

    radio.mu.mem_write(air.s['batching'], b'\x02')
    check('diagnostic reply uses the negotiated wide batch',
          air.req(b'\xf0O\x6b') is None)
    air.call(air.s['batch_close'])
    frames = air.frames_up()
    check('one wide batch reached the normal radio uplink', len(frames) == 1 and frames[0][0] == 0xc8)
    bits = ''.join(f'{byte:08b}' for byte in frames[0][1:])
    check('batch contains a single 41-byte raw record',
          bits[:5] == '00000' and bits[5:7] == '11' and int(bits[7:14], 2) == 40)
    payload = bytes(int(bits[i:i + 8], 2) for i in range(14, 14 + 41 * 8, 8))
    check('batched diagnostic record preserves the tag, flags and counters',
          payload == b'\xf0O\x01\x6b\x05' + struct.pack('<9I', 1, 1, 1, 1, 1, 1, 1, 2, 1))


if __name__ == '__main__':
    main()
