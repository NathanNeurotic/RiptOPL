RiptOPL's former Neutrino i.LINK pair (no longer shipped)
==========================================================

Kits built before 2026-12-05 replaced neutrino/modules/iLinkman.irx and IEEE1394_bd_mini.irx
with these two files, RiptOPL's modified pair (modules/ilink/). With them FifthFox's
i.LINK drive was not found after a game's IOP reset, while the stock PS2SDK pair (the
one the menu and Ember load) finds it. Every kit (and Launchstation's) now keeps
Neutrino's own two files, unchanged.

These files stay only so a Neutrino launch can recognise a folder that still holds
them: src/sources/bdmlaunch.cpp KIT_ILINK* (size and CRC-32) describe exactly these
bytes, and RiptOPL then says to copy the two files from a current kit.

Built by: RiptOPL CI at commit bda1fd2 (rolling v1.2.0-Beta-4442, LLVM):
  iLinkman.irx          13,791 B  crc32 6edcd775  sha256 506336dcc30bfe44db3a53366d77473f4de27663c4d93878fd6a93d74aad73d7
  IEEE1394_bd_mini.irx  11,503 B  crc32 c3ac9b0f  sha256 b9eae3e73ed7613d9da85062f5329e38e08d77e56300882e93df46b09e466fb0
Licence:  Academic Free License 2.0 (the ps2sdk sources' licence).
