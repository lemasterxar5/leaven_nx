#!/usr/bin/env python3
# Copyright 2026 leaven_nx contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Takes apart the instruction pairs uam gets wrong.

devkitPro's uam (1.1.0) issues some instructions two at a time. Two kinds of
pair go wrong on the console, with no error:

- Both read constants. There is one port for them, and one of the two gets
  garbage. A texture read counts: it takes its handle from there.
- The second waits for a barrier set in the cycle before. A wait only sees
  what was set two cycles earlier; the compiler keeps that distance except
  through a pair.

FSR 1 had five of them around its gathers and took wrong colours.

The second instruction goes one cycle later instead. Nothing else changes:
the same instructions in the same order, none of them earlier than it was.

settle-shader-timing.py [--all] [--dry-run] <shader.dksh>...
    --all      take every pair apart
    --dry-run  say what would change, and fail if anything would
"""

import struct
import sys

COMPUTE = 5
HEADER = 0x50  # before the code of a graphics shader
NO_BARRIER = 7


def reads_constants(op):
    """By opcode; when in doubt, yes: the cost is one cycle."""
    top = op >> 56
    return (
        (top >> 4) == 0x4  # operand from a constant buffer
        or 0x51 <= top <= 0x54  # the same, as third operand
        or 0xC0 <= top <= 0xCF  # textures
        or 0xD8 <= top <= 0xDF
        or top in (0xEB, 0xEF)  # images; LDC and the attributes
    )


class Program:
    """The instructions of one program: three to a group, after the word
    with their timing."""

    def __init__(self, data, index):
        magic, _, control, code_size, programs, _ = struct.unpack_from("<6I", data, 0)
        if magic != 0x48534B44:
            raise ValueError("not a DKSH file")
        stage, entry = struct.unpack_from("<2I", data, programs + 64 * index)
        self.data = data
        self.start = control + entry + (0 if stage == COMPUTE else HEADER)
        if (self.start - control) % 32 != 0:
            raise ValueError("the code is not where it should be")
        self.count = (control + code_size - self.start) // 32 * 3

    def op(self, index):
        return struct.unpack_from("<Q", self.data, self.start + index // 3 * 32 + 8 + index % 3 * 8)[0]

    def timing(self, index):
        word = struct.unpack_from("<Q", self.data, self.start + index // 3 * 32)[0]
        return (word >> (21 * (index % 3))) & 0x1FFFFF

    def set_timing(self, index, value):
        at = self.start + index // 3 * 32
        shift = 21 * (index % 3)
        word = struct.unpack_from("<Q", self.data, at)[0]
        word = word & ~(0x1FFFFF << shift) | value << shift
        struct.pack_into("<Q", self.data, at, word)


def settle(program, everything):
    """How many pairs were taken apart."""
    changed = 0
    time = 0
    set_at = {}
    for index in range(program.count):
        timing = program.timing(index)
        stall = timing & 0xF
        # 0x7E0 is what the filling after the end has.
        if stall == 0 and timing & 0x10 and index + 1 < program.count:
            waits = program.timing(index + 1) >> 11 & 0x3F
            early = any(waits >> bar & 1 and time - at < 2 for bar, at in set_at.items())
            if everything or early or (reads_constants(program.op(index)) and reads_constants(program.op(index + 1))):
                # As every instruction that goes alone: one cycle.
                timing = timing & ~0x1F | 1
                program.set_timing(index, timing)
                stall = 1
                changed += 1
        for shift in (5, 8):
            bar = timing >> shift & 7
            if bar != NO_BARRIER:
                set_at[bar] = time
        time += stall
    return changed


def main(arguments):
    everything = "--all" in arguments
    dry = "--dry-run" in arguments
    found = 0
    for path in (each for each in arguments if not each.startswith("--")):
        with open(path, "rb") as file:
            data = bytearray(file.read())
        programs = struct.unpack_from("<6I", data, 0)[5]
        changed = sum(settle(Program(data, index), everything) for index in range(programs))
        found += changed
        if dry:
            print(f"{path}: {changed}")
        elif changed:
            with open(path, "wb") as file:
                file.write(data)
    return 1 if dry and found else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
