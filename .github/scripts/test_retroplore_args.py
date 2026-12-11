"""Exercise the retrOPLore argument builder and ELF preflight."""

import os
from pathlib import Path
import struct
import subprocess
import tempfile


root = Path(__file__).resolve().parents[2]
source = (root / "src/sources/retroplore.cpp").read_text(encoding="utf-8")
start = source.index("static bool retroploreElfCanLoad(")
preflight = source[start:source.index("\n}\n", start) + 2]
harness = r'''
#include "include/retroplore_args.h"
#include <cassert>
#include <string>

#ifndef _WIN32
#include <elf.h>
#include <fcntl.h>
#include <stdint.h>
#include <unistd.h>
using u64 = uint64_t;
@PREFLIGHT@
#endif

int main(int argc, char *argv[])
{
#ifndef _WIN32
    for (int i = 1; i < argc; ++i) {
        const int fd = open(argv[i], O_RDONLY);
        assert(fd >= 0);
        assert(retroploreElfCanLoad(fd) == (i == 1));
        close(fd);
    }
#else
    (void)argc;
    (void)argv;
#endif
    const char *elf = "mass0:/RETROPLORE/retrOPLore.elf";
    RetroploreArgs args{};
    assert(!args.build(elf, "-bsd=usb", "mass0:/DVD/My Game.iso", RETROPLORE_093, 0xc1,
                       "-dbc -mc0=\"mass0:/VMC/My Game.bin\"", nullptr, false));
    assert(args.argc == 7);
    assert(!strcmp(args.argv[2], "-dvd=mass0:/DVD/My Game.iso"));
    assert(!strcmp(args.argv[3], "-core=093"));
    assert(!strcmp(args.argv[4], "-gc=178"));
    assert(!strcmp(args.argv[6], "-mc0=mass0:/VMC/My Game.bin"));

    assert(!args.build(elf, "-bsd=ata", "hdl:PP.HDL.TEST", RETROPLORE_093PLUS, 0xc1,
                       "-logo -hdd-spindown=10", nullptr, false));
    assert(!strcmp(args.argv[4], "-gc=17"));
    assert(!strcmp(args.argv[6], "-hdd-spindown=10"));

    const char *network[] = {"-smb-ip=192.168.1.10", "-ip=192.168.1.50", "-nm=255.255.255.0",
                             "-gw=192.168.1.1", "-smb-share=PS2", "-smb-user=ps2", nullptr};
    assert(!args.build(elf, "-bsd=smb", "/DVD/TEST.iso", RETROPLORE_093PLUS, 0, "", network, false));
    assert(!strcmp(args.argv[4], network[0]));
    assert(args.argc == 10);

    assert(!args.build(elf, "-bsd=usb", "mass0:/ul.12345678.SLUS_200.62.00", RETROPLORE_093PLUS, 0,
                       "", nullptr, true));
    assert(!strcmp(args.argv[4], "-ul"));

    for (const char *option : {"-qb", "-core=093", "-dvd=bad", "-hdpro", "-mc0=\"unclosed", "-logo"})
        assert(args.build(elf, "-bsd=usb", "mass0:/DVD/TEST.iso", RETROPLORE_093, 0, option, nullptr, false));
    const std::string longPath = "mass0:/DVD/" + std::string(200, 'x') + ".iso";
    assert(args.build(elf, "-bsd=usb", longPath.c_str(), RETROPLORE_093PLUS, 0, "", nullptr, false));
    assert(args.build(elf, "-bsd=smb", "/DVD/TEST.iso", RETROPLORE_093PLUS, 0, "-dbc -dbc -dbc", network, false));
}
'''

with tempfile.TemporaryDirectory() as directory:
    work = Path(directory)
    source = work / "test.cpp"
    source.write_text(harness.replace("@PREFLIGHT@", preflight), encoding="utf-8")
    header = struct.pack("<16sHHIIIIIHHHHHH", b"\x7fELF\1\1\1", 2, 8, 1, 0x100000,
                         52, 0, 0, 52, 32, 1, 0, 0, 0)
    program = struct.pack("<8I", 1, 84, 0x100000, 0x100000, 4, 4, 5, 4)
    complete = header + program + bytes(4)
    fixtures = []
    for name, data in (("complete", complete), ("header", header[:4]), ("table", complete[:83]),
                       ("segment", complete[:-1]), ("wrong-machine", complete[:18] + b"\x03\0" + complete[20:])):
        path = work / (name + ".elf")
        path.write_bytes(data)
        fixtures.append(str(path))
    binary = work / "test.exe"
    subprocess.run(
        [os.environ.get("CXX", "c++"), "-std=c++17", "-Wall", "-Wextra", "-Werror",
         "-I", str(root), str(source), "-o", str(binary)], check=True
    )
    subprocess.run([str(binary), *fixtures], check=True)

print("retrOPLore USB, ATA, SMB, quoting, legacy modes and budget checks passed.")
