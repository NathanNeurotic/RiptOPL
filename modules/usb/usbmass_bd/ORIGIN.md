# USB mass storage driver provenance

Source: ps2build/sdk-core tag `v2026.11.10` (commit `a3e4956`), `core/usbmass_bd/src`, the
driver RiptOPL embedded (as `usbmass_bd_mini`) before this copy. Same copy as Launchstation's
`iop/usbmass_bd` (Launchstation PR #364). Same code as ps2dev/ps2sdk
`iop/usb/usbmass_bd` at `0c36f32`. Copyright notices are kept; licence AFL-2.0 (LICENSE).

Built by the `usbmass_bd_mini_fork` target in ps2.yaml with `MINI_DRIVER` (as sdk-core builds
`usbmass_bd_mini`) and embedded under the SDK name `usbmass_bd`, so both the menu
(`bdmsupport.cpp`, `bdmdevices.cpp`) and the in-game module list (`system.cpp`) get this copy.

Changes, all for two USB drives plugged in at once:

1. `usb_mass.c`: one command at a time across both drives. `usb_queue_cmd` builds every
   command in one static block (`ucmd`, with the static `tag`) shared by both drives, with
   no lock. The update thread (a drive starting up), the BDM thread (reading a partition
   table) and the file server (reading a folder) can each be sending a command to a
   different drive at the same time. The second caller then overwrote the first caller's
   command before the USB controller sent it, so one drive received the other drive's
   command and the first caller waited forever for a status that never came (no timeout).
   A semaphore now covers the whole command. The USB 1.1 bus is shared by both ports, so
   this costs no real throughput.
2. `scsi.c`: start-up tries a drive for a bounded time. The `TEST UNIT READY` loop had no
   limit and no delay. A drive marked offline (after a failed reset) fails every command at
   once, so the loop spun forever in the update thread (priority 0x10) and starved the rest
   of the IOP. It now waits 10 ms between tries and gives up after 1000 tries (about 10 s,
   enough for a spinning-up hard drive). A try is the whole start-up, not only
   `TEST UNIT READY`: a drive that is still waking up may fail any of its commands, and one
   failed INQUIRY or READ CAPACITY left the drive out.
3. `scsi.c`: a drive whose start-up failed is not handed to BDM. It has no size, and BDM's
   connect message divides by the sector size.

Smaller fixes found in review of this copy:

4. `scsi.c`: a request that starts below the 32-bit LBA limit but ends above it uses
   READ/WRITE(16), not READ/WRITE(10).
5. `scsi.c`: a drive that reports a sector size of 0 is left out (the size math divides by it).
6. `usb_mass.c`: a zero-length packet ends a bulk transfer instead of asking again forever, and
   the command fails if data was still missing.
7. `usb_mass.c`: a drive that does not answer when its configuration or interface is set is
   asked again every 100 ms while it is plugged in. One unanswered request used to drop it,
   and its slot stayed taken even after it was unplugged.
8. `usb_mass.c`: a status read (CSW) that returns no bytes is read again, and one cut off
   part-way fails the command with reset recovery, instead of either being taken as success.
9. `scsi.c`: a drive unplugged during start-up stops the start-up instead of using a cleared pointer.
10. `usb_mass.c`: start-up fails cleanly if the driver's semaphores cannot be created, and frees
    the one that was created.
11. `scsi.c`: a drive unplugged during its last start-up step is not handed to BDM.
12. `usb_mass.c`: a reset recovery that failed is tried again before the next command. It used
    to leave the drive offline for good: every later command was refused without asking the drive.

Host test: `.github/scripts/test_usbmass_two_drives.py` runs this source against two fake drives.
Pass that script sdk-core's `core/usbmass_bd/src` to see the unpatched driver fail (a
command never finishes; the offline drive never gives up).

On a real PS2 both of two USB drives come up and a game plays from one of them. The faults
above were only reproduced in the host test. It uses host threads and fake drives; it does not
emulate USB timing, real drives or the IOP scheduler. The same code ships in sdk-core's
`usbmass_bd` and `usbmass_bd_mini`, which other PS2 apps use, so the fix belongs upstream
too. Remove this copy once sdk-core carries these changes.
