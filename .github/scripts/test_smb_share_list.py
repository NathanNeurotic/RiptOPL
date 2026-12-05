"""The SMB share list, from a real server's reply to the names the menu shows.

A tester's Windows 10 server (Portuguese locale) answered NetShareEnum with 9 shares; the menu showed
3 rows with no names. The reply below is that server's DCE/RPC response, byte for byte, from the
tester's capture. The test runs smb2man.c's own parser on it, then sends each entry the way the IOP
does: by SIF DMA, which writes from the EE address with its low 4 bits dropped (the EE DMAC needs
16-byte addresses; PCSX2's dmaGetAddr masks them the same way). The menu's share array must therefore
start on a 16-byte boundary. The released build had it 12 bytes past one (0x0066B71C), so every short
name arrived 12 bytes early and read as empty.
"""
from pathlib import Path
import os
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SMB2MAN = ROOT / "modules/network/smb2man/smb2man.c"
ETHSUPPORT = ROOT / "src/sources/ethsupport.cpp"

# The response PDU (header included) the PS2 read from \PIPE\srvsvc. Both enumerations in the
# capture got the same bytes.
REPLY = bytes.fromhex(
    "05000203100000001003000002000000f802000000000000010000000100000000000200090000000400020009000000"
    "08000200000000800c00020010000200000000801400020018000200000000001c000200200002000000008024000200"
    "28000200000000802c00020030000200000000803400020038000200030000803c000200400002000000000044000200"
    "48000200000000004c000200070000000000000007000000410044004d0049004e002400000000001500000000000000"
    "15000000410064006d0069006e0069007300740072006100e700e3006f002000720065006d006f007400610000000000"
    "03000000000000000300000043002400000000001d000000000000001d0000005200650063007500720073006f002000"
    "63006f006d00700061007200740069006c006800610064006f0020007000610064007200e3006f000000000002000000"
    "000000000200000044000000010000000000000001000000000000000300000000000000030000004400240000000000"
    "1d000000000000001d0000005200650063007500720073006f00200063006f006d00700061007200740069006c006800"
    "610064006f0020007000610064007200e3006f000000000003000000000000000300000045002400000000001d000000"
    "000000001d0000005200650063007500720073006f00200063006f006d00700061007200740069006c00680061006400"
    "6f0020007000610064007200e3006f000000000003000000000000000300000048002400000000001d00000000000000"
    "1d0000005200650063007500720073006f00200063006f006d00700061007200740069006c006800610064006f002000"
    "7000610064007200e3006f00000000000500000000000000050000004900500043002400000000000b00000000000000"
    "0b0000004900500043002000720065006d006f0074006f00000000000400000000000000040000004f0050004c000000"
    "010000000000000001000000000000000400000000000000040000005000530033000000010000000000000001000000"
    "00000000090000000000000000000000"
)
STUB = REPLY[24:]  # smb2man_share_list drops each fragment's 24-byte header


def function(code: str, start: str) -> str:
    first = code.index(start)
    depth = 0
    for i in range(code.index("{", first), len(code)):
        depth += {"{": 1, "}": -1}.get(code[i], 0)
        if depth == 0:
            return code[first:i + 1] + "\n"
    raise AssertionError(start)


code = SMB2MAN.read_text(encoding="utf-8")
parser = "".join(function(code, s) for s in (
    "static uint32_t rd32(",
    "static void smb2man_name_utf8(",
    "static int smb2man_ndr_string(",
    "static int smb2man_share_entries(",
))

# The menu's side: the array the driver writes is 64-byte aligned, and its cache lines are written
# back and dropped on both sides of the request.
menu = ETHSUPPORT.read_text(encoding="utf-8")
decl = re.search(r"static ShareEntry_t sharelist\[128\][^;]*;", menu)
assert decl and "aligned(64)" in decl.group(0), "sharelist must be __attribute__((aligned(64))): " + str(decl)
call = menu.index("count = smbGetShareList(gEthSupport.base(), &getsharelist);")
assert "SifWriteBackDCache(sharelist, sizeof(sharelist));" in menu[call - 200:call]
assert "SifWriteBackDCache(sharelist, sizeof(sharelist));" in menu[call:call + 200]

harness = r'''
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef struct { char ShareName[256]; char ShareComment[256]; } ShareEntry_t;
typedef struct { void *EE_addr; int maxent; } smbGetShareList_in_t;

static uint8_t ee[0x10000]; // EE RAM; an EE address here is an offset into it

// SIF DMA to the EE: qwords, from the address with its low 4 bits dropped.
static void smb2man_send_ee(void *src, int size, void *ee_addr)
{
    uintptr_t at = (uintptr_t)ee_addr & ~(uintptr_t)15;
    assert(size % 16 == 0 && at + size <= sizeof(ee));
    memcpy(ee + at, src, size);
}
''' + parser + r'''
static uint8_t stub[] = { STUB_BYTES };

// The menu's view: n entries read at base, as EthSource::update reads them.
static int list(uintptr_t base, const char *names[], int *n)
{
    uint8_t copy[sizeof(stub) + sizeof(ShareEntry_t)];
    smbGetShareList_in_t in = { (void *)base, 128 };
    ShareEntry_t *e;
    int i;

    memset(ee, 0, sizeof(ee));
    memcpy(copy, stub, sizeof(stub));
    *n = smb2man_share_entries(copy, sizeof(stub), &in, (ShareEntry_t *)(copy + sizeof(stub)));
    for (i = 0; i < *n; i++) {
        e = (ShareEntry_t *)(ee + base + i * sizeof(ShareEntry_t));
        if (strcmp(e->ShareName, names[i]) != 0)
            return 0;
    }
    return 1;
}

int main(void)
{
    const char *disk[] = { "ADMIN$", "C$", "D", "D$", "E$", "H$", "OPL", "PS3" };
    uint8_t *p, *end;
    char s[256];
    int n, count = 0;

    // The parser: the 8 disk shares of 9, in order, the drive roots (0x80000000) included; IPC$ dropped.
    assert(list(0x1000, disk, &n) && n == 8);

    // Every name and comment, Portuguese ones included, decodes to the UTF-8 the test expects.
    p = stub + 24 + 9 * 12;
    end = stub + sizeof(stub);
    while (count < 18 && smb2man_ndr_string(&p, end, s, sizeof(s)) == 0)
        printf("%s\n", s), count++;
    assert(count == 18);

    // The released menu's array sat 12 bytes past a 16-byte boundary: every name read empty.
    assert(!list(0x100c, disk, &n) && n == 8);
    assert(((ShareEntry_t *)(ee + 0x100c))->ShareName[0] == '\0');

    // Any 16-byte-aligned array gets the names whole.
    assert(list(0x1010, disk, &n) && n == 8);
    puts("ok");
    return 0;
}
'''.replace("STUB_BYTES", ",".join(str(b) for b in STUB))

expected = []
p = 24 + 9 * 12
for _ in range(18):
    units = int.from_bytes(STUB[p + 8:p + 12], "little")
    expected.append(STUB[p + 12:p + 12 + units * 2].decode("utf-16-le").rstrip("\0"))
    p += 12 + ((units * 2 + 3) & ~3)
assert "Administração remota" in expected and "Recurso compartilhado padrão" in expected

with tempfile.TemporaryDirectory() as tmp:
    src = os.path.join(tmp, "share_list.c")
    exe = os.path.join(tmp, "share_list")
    Path(src).write_text(harness, encoding="utf-8")
    subprocess.run(["cc", "-std=gnu99", "-Wall", "-Wno-unused-function", "-fsanitize=address,undefined",
                    "-fno-sanitize-recover=undefined", "-g", "-O1", src, "-o", exe], check=True)
    out = subprocess.run([exe], check=True, capture_output=True).stdout.decode("utf-8").splitlines()
    assert out[:18] == expected, out
    assert out[18] == "ok"

print("SMB share list: the tester's 9-share reply lists its 8 disk shares, drive roots included; the menu's array is DMA-aligned")
