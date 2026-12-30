"""Verify GSHandler trap emulation invariants in ee_core/src/gsm_engine.S.

These four checks guard against silent memory corruption and branch-delay crashes
whenever GS register trapping is active (GSM or TRACK_ONLY for IGR menu / RA):
1. get_access_info sign-extends the 16-bit load/store offset.
2. B_taken sign-extends the 16-bit branch offset before shifting by 2.
3. B_com1 masks the 5-bit REGIMM rt field (0x1F) so BD_t2 cannot be indexed out of bounds.
4. not_wanted_reg preserves exact store width (sb/sh/sw/sd/sq) and masks 32-bit sw writes.
"""
from pathlib import Path
import re

root = Path(__file__).resolve().parents[2]
src = (root / "ee_core/src/gsm_engine.S").read_text(encoding="utf-8")


def section(start_label: str, end_label: str) -> str:
    s = src.index(start_label)
    e = src.index(end_label, s)
    return src[s:e]


gai = section("get_access_info:", "lb_op:")
assert "andi    $v0, $v0, 0xFFFF" not in gai, "get_access_info must sign-extend, not zero-extend, imm16"
assert re.search(r"sll\s+\$v0,\s*\$v0,\s*16", gai), "get_access_info missing sll 16"
assert re.search(r"sra\s+\$v0,\s*\$v0,\s*16", gai), "get_access_info missing sra 16"

bt = section("B_taken:", "B_BLTZ:")
assert "0xFFFF" not in bt, "B_taken must sign-extend branch offset"
assert re.search(r"sll\s+\$k1,\s*\$k0,\s*16", bt), "B_taken missing sll 16"
assert re.search(r"sra\s+\$k1,\s*\$k1,\s*14", bt), "B_taken missing sra 14"

bc1 = section("B_com1:", "B_com0:")
assert re.search(r"andi\s+\$k1,\s*\$k1,\s*0x1F", bc1), "B_com1 must mask rt to 5 bits (0x1F)"

hsw = section("have_some_write:", "not_wanted_reg:")
assert re.search(r"move\s+\$t8,\s*\$v1", hsw), "have_some_write must save opcode offset in $t8"
assert re.search(r"move\s+\$t9,\s*\$a1", hsw), "have_some_write must save &MIPS_Regs[rt] in $t9"
assert re.search(r"dsll32\s+\$a1,\s*\$a1,\s*0", hsw) and re.search(r"dsrl32\s+\$a1,\s*\$a1,\s*0", hsw), (
    "have_some_write must zero-extend 32-bit sw writes"
)

nwr = section("not_wanted_reg:", "ignore:")
for op in ("sb", "sh", "sw", "sd", "sq"):
    assert re.search(rf"\b{op}\s+\$a1,\s*0\(\$a3\)", nwr), f"not_wanted_reg missing {op} store"
assert re.search(r"lq\s+\$a1,\s*0\(\$t9\)", nwr), "not_wanted_reg must load 128-bit value with lq for sq"

print("PASS: gsm_engine.S sign-extension, BD_t2 mask, and store-width preservation verified")
