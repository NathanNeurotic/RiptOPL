"""Exercise the actual retrOPLore argument builder and the child-loader budget."""

import os
from pathlib import Path
import subprocess
import tempfile


root = Path(__file__).resolve().parents[2]
harness = r'''
#include "include/retroplore_args.h"
#include <cassert>
#include <string>

int main()
{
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
    source.write_text(harness, encoding="utf-8")
    binary = work / "test.exe"
    subprocess.run(
        [os.environ.get("CXX", "c++"), "-std=c++17", "-Wall", "-Wextra", "-Werror",
         "-I", str(root), str(source), "-o", str(binary)], check=True
    )
    subprocess.run([str(binary)], check=True)

print("retrOPLore USB, ATA, SMB, quoting, legacy modes and budget checks passed.")
