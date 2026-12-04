The one i.LINK pair every Neutrino kit ships
=============================================

Every RiptOPL install kit (standard and RetroAchievements, and so the RiptOPLite RA
ZIPs, which take the RA kit's neutrino/ folder) replaces neutrino/modules/iLinkman.irx
and neutrino/modules/IEEE1394_bd_mini.irx with these two files. Launchstation's kit
ships the same two files (its ship/neutrino-ilink/), so these two modules are the same
in every kit. The rest of neutrino/ is not interchangeable: the RA edition needs the RA
kit's NULD runtime (RA-EDITION-NEUTRINO.txt), so keep each folder with its own loader.

Why one pinned copy: the editions are built with different compilers (the standard
edition with LLVM, the RA and Lite editions with GCC), so each edition's own build of
the same source has different bytes. Copying each edition's own build made the RA
kit's pair differ from the standard kit's and from Launchstation's, and a folder from
one kit was reported as "older" by the other.

These are the standard (LLVM) edition's build. tools/package_edition.py refuses to
package the standard edition when its fresh build differs from these files, so a
change to modules/ilink/ cannot ship until this copy is refreshed:

  1. copy dist/editions/riptopl/iLinkman.irx and IEEE1394_bd_mini.irx here;
  2. update NEUTRINO_ILINK in tools/package_edition.py (SHA-256) and the
     KIT_ILINK* size and CRC-32 values in src/sources/bdmlaunch.cpp;
  3. copy the same two files to Launchstation's ship/neutrino-ilink/ and update its
     pins (scripts/package_kit.py, src/neutrino_iso.c).

Source:   modules/ilink/ (forked from ps2dev/ps2sdk; see each module's ORIGIN.txt)
Built by: RiptOPL CI at commit bda1fd2 (rolling v1.2.0-Beta-4442, LLVM), byte for
          byte from RIPTOPL-v1.2.0-Beta-4442.zip neutrino/modules/ (unchanged
          through Beta-4444):
  iLinkman.irx          13,791 B  crc32 6edcd775  sha256 506336dcc30bfe44db3a53366d77473f4de27663c4d93878fd6a93d74aad73d7
  IEEE1394_bd_mini.irx  11,503 B  crc32 c3ac9b0f  sha256 b9eae3e73ed7613d9da85062f5329e38e08d77e56300882e93df46b09e466fb0
Licence:  Academic Free License 2.0 (the ps2sdk sources' licence).
