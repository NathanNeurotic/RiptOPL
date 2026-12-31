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
dispatch = nwr[:nwr.index("do_store_sw:")]
assert re.search(r"sd\s+\$a1,\s*0\(\$a3\)", dispatch), "not_wanted_reg default path missing sd store"

selectors = dict(
    re.findall(
        r"addiu\s+\$v1,\s*\$t8,\s*(-0x[0-9A-Fa-f]+)\s*(?:#[^\n]*)?\n\s*beqz\s+\$v1,\s*(\w+)",
        dispatch,
    )
)
blocks = {}
for m in re.finditer(r"(do_store_\w+):\n([\s\S]*?)(?=\ndo_store_\w+:|\Z)", nwr):
    blocks[m.group(1)] = m.group(2)

expected = (
    ("-0xAC", r"\bsw\s+\$a1,\s*0\(\$a3\)"),
    ("-0x7C", r"\blq\s+\$a1,\s*0\(\$t9\)[\s\S]*\bsq\s+\$a1,\s*0\(\$a3\)"),
    ("-0xA4", r"\bsh\s+\$a1,\s*0\(\$a3\)"),
    ("-0xA0", r"\bsb\s+\$a1,\s*0\(\$a3\)"),
)
for imm, pat in expected:
    label = selectors.get(imm)
    assert label in blocks, f"missing selector or target block for {imm}"
    assert re.search(pat, blocks[label]), f"{imm} -> {label} does not emit expected store"

# #980: B_skip must advance ErrorEPC past the already-emulated delay slot (+8, not +4).
bskip = section("B_skip:", "B_set_epc:")
assert re.search(r"addiu\s+\$t0,\s*\$t2,\s*8", bskip), "B_skip must advance ErrorEPC by +8"
assert not re.search(r"addiu\s+\$t0,\s*\$t2,\s*4", bskip), "B_skip must not advance ErrorEPC by +4"

# #981: link register emulation for JALR (rd != 0, rs read before rd write), JAL, BLTZAL, BGEZAL, BLTZALL, BGEZALL.
bjalr = section("B_JALR:", "B_JAL:")
assert re.search(r"lw\s+\$t0,\s*0\(\$t0\)", bjalr), "B_JALR must read rs target before writing rd"
assert re.search(r"srl\s+\$k1,\s*\$k0,\s*11", bjalr), "B_JALR must extract rd field"
assert re.search(r"beqz\s+\$k1,\s*B_set_epc", bjalr), "B_JALR must guard rd == 0 ($zero)"
assert re.search(r"addiu\s+\$t1,\s*\$t2,\s*8", bjalr) and re.search(r"sd\s+\$t1,\s*0\(\$k1\)", bjalr), (
    "B_JALR must write ErrorEPC+8 to MIPS_Regs[rd]"
)
assert bjalr.index("lw      $t0, 0($t0)") < bjalr.index("sd      $t1, 0($k1)"), (
    "B_JALR must read rs before storing rd"
)

for start, end in (
    ("B_JAL:", "B_J:"),
    ("B_BGEZALL:", "B_likely:"),
    ("B_BLTZAL:", "B_BLTZ:"),
    ("B_BGEZAL:", "B_BGEZ:"),
):
    blk = section(start, end)
    assert re.search(r"addiu\s+\$k1,\s*\$t2,\s*8", blk) and re.search(r"sd\s+\$k1,\s*0x1F0\(\$t1\)", blk), (
        f"{start} must write ErrorEPC+8 to MIPS_Regs[$ra]"
    )

final_exit = section("GSHandler_Final_Exit:", "end_GSHandler:")
assert re.search(r"lq\s+\$at,\s*0x010\(\$k1\)", final_exit) and re.search(r"lq\s+\$s7,\s*0x170\(\$k1\)", final_exit), (
    "GSHandler_Final_Exit must restore caller/callee regs after JALR rd updates"
)

# #982: have_CSR_read emulates iff Source_SMODE2.INT == 1 && Target_SMODE2.INT == 0,
# and Hook_SetGsCrt re-seeds Source_SMODE2 from GSMSourceSetGsCrt.
csr = section("have_CSR_read:", "exit_GSHandler:")
assert re.search(r"xori\s+\$t1,\s*\$t1,\s*1", csr) and re.search(r"beqz\s+\$t0,\s*not_wanted_reg_read", csr), (
    "have_CSR_read must gate on Source_SMODE2.INT && !Target_SMODE2.INT"
)
hook = section("Skip_Call_Original_SetGsCrt:", ".end  Hook_SetGsCrt")
assert re.search(r"la\s+\$t0,\s*GSMSourceSetGsCrt", hook) and re.search(r"sd\s+\$v0,\s*Source_SMODE2\(\$t0\)", hook), (
    "Hook_SetGsCrt must re-seed Source_SMODE2 from GSMSourceSetGsCrt"
)

# #983: dead timing/DISPFB override handlers pruned from gsm_engine.S and gsm_engine_adv.S.
adv = (root / "ee_core/src/gsm_engine_adv.S").read_text(encoding="utf-8")
for dead in ("have_SMODE1_write", "have_SRFSH_write", "have_SYNCH1_write", "have_SYNCH2_write", "have_SYNCV_write", "have_DISPFB_write"):
    assert dead not in src and dead not in adv, f"dead handler {dead} should be removed"

# #987: have_DISPLAY_write guards zero Source_Pixels_Width and Source_Pixels_Height before second divu.
disp = section("have_DISPLAY_write_1:", "have_CSR_read:")
assert len(re.findall(r"beqz\s+\$t4,\s*have_DISPLAY_write_fallback", disp)) == 2, (
    "have_DISPLAY_write must guard both horizontal and vertical second divu"
)
fb = section("have_DISPLAY_write_fallback:", "have_CSR_read:")
assert re.search(r"move\s+\$v0,\s*\$v1", fb), "have_DISPLAY_write_fallback must return Target_DISPLAY ($v1)"

print("PASS: gsm_engine.S trap emulation, branch-delay, CSR gate, and DISPLAY div-by-zero invariants verified")
