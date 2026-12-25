#!/usr/bin/env python3
"""The in-game core's link script leaves no room unused between two sections.

ee_core has 76 KB for code, data and stack together, so padding between sections comes straight off the
stack, and the link fails below 3 KB of it. This links a small object with the real script and the host's
ld: every section starts where the one before it ends, crt0 can clear from _fbss without touching data, a
buffer that the IOP writes into shares no cache line with data, and the two MIPS metadata sections, which
nothing on the console reads, are not loaded.
"""
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SCRIPT = Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT / "ee_core/linkfile"
CACHE_LINE = 64
QUADWORD = 16  # what crt0's sq and the SIF DMA work in

# Sizes one past a multiple of 128: rounding the next start up to 128 leaves a gap of up to 127 bytes.
OBJECT = """
    .section .text,"ax",%progbits
    .globl _start
_start:
    .fill 129, 1, 1
    .section .reginfo,"a",%progbits
    .fill 24, 1, 2
    .section .MIPS.abiflags,"a",%progbits
    .fill 24, 1, 3
    .section .rodata,"a",%progbits
    .fill 129, 1, 4
    .section .data,"aw",%progbits
    .balign 16
    .fill 129, 1, 5
    .section .sbss,"aw",%nobits
    .skip {small_bss}
    .section .bss,"aw",%nobits
    .balign 64
    .globl dma_buffer
dma_buffer:
    .skip 65
"""


def run(*command):
    return subprocess.run([str(part) for part in command], check=True, capture_output=True, text=True).stdout


def link(directory, small_bss):
    """The loaded sections as (start, end, name) in address order, and the symbols."""
    source, obj, elf = (Path(directory) / name for name in ("core.s", "core.o", "core.elf"))
    source.write_text(OBJECT.format(small_bss=small_bss), encoding="utf-8")
    run("gcc", "-c", source, "-o", obj)
    run("objcopy", "--remove-section=.note.gnu.property", obj)  # some x86 assemblers add one
    run("ld", "-static", "-T", SCRIPT, obj, "-o", elf)
    sections = []
    for line in run("readelf", "-SW", elf).splitlines():
        fields = line.partition("]")[2].split()
        if len(fields) >= 7 and "A" in fields[6]:
            start, size = int(fields[2], 16), int(fields[4], 16)
            if size:
                sections.append((start, start + size, fields[0]))
    symbols = {name: int(value, 16) for value, _, name in (line.split() for line in run("nm", elf).splitlines())}
    return sorted(sections), symbols


for small_bss in (0, 5):  # none in any build today
    case = f"{small_bss} bytes of .sbss"
    with tempfile.TemporaryDirectory() as directory:
        sections, symbols = link(directory, small_bss)

    names = [name for _, _, name in sections]
    assert names == [".text", ".rodata", ".data"] + [".sbss"] * bool(small_bss) + [".bss"], (case, names)
    for (_, end, before), (start, _, name) in zip(sections, sections[1:]):
        needs = CACHE_LINE if name == ".bss" else QUADWORD
        assert 0 <= start - end < needs, f"{case}: {start - end} bytes unused between {before} and {name}"

    # crt0 clears whole quadwords from _fbss up to _end, the top of the stack.
    data_end = next(end for _, end, name in sections if name == ".data")
    cleared = next(start for start, _, name in sections if name in (".sbss", ".bss"))
    assert symbols["_fbss"] % QUADWORD == 0, (case, "crt0 would clear the end of .data")
    assert data_end <= symbols["_fbss"] <= cleared, (case, "crt0 would clear too much or too little")
    assert symbols["_end"] >= sections[-1][1], (case, "crt0 would stop before the end of .bss")

    # The IOP writes whole cache lines behind the EE's back.
    assert symbols["dma_buffer"] % CACHE_LINE == 0 and symbols["dma_buffer"] >= data_end, case

print("PASS: ee_core's sections follow each other without gaps, and only what the console needs is loaded")
