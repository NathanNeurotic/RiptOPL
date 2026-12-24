/* Private, versioned RiptOPL BDM allocation contract. Shared by EE, genvmc and the bdmfs_fatfs fork.
 * Success is a positive magic value; an unsupported ioctl returning zero fails.
 */
#ifndef VMC_ALLOC_H
#define VMC_ALLOC_H
#define VMC_ALLOC_CAPS        0x564D4300
#define VMC_ALLOC_RESERVE     0x564D4301
#define VMC_ALLOC_VERIFY      0x564D4302
#define VMC_ALLOC_V1          0x564D0101
#define VMC_CREATE_CONTIGUOUS 1
/* Ported from RIPPS2 build 114 (akilluminati47/RIPPS2): a volume's free clusters, total clusters, cluster bytes and
 * FatFs fs_type (1 FAT12, 2 FAT16, 3 FAT32, 4 exFAT), four u32 into the devctl's out buffer. Drive Status shows it.
 * f_getfree reads exFAT's bitmap or FAT32's FAT once (FAT32 trusts a valid FSINFO), then keeps the count. Same number
 * as RIPPS2's, but clusters, not KB: KB in a u32 stops at 4 TB. RiptOPL's menu and its embedded driver ship together. */
#define BDM_DEVCTL_VOLINFO    0x52500002
/* Which volume a unit holds, for telling a swapped stick from the same one without reading its folders: four u32 --
 * the boot sector's volume serial number, the FatFs fs_type, the cluster count and the volume's first sector. One
 * sector read; nothing is walked. */
#define BDM_DEVCTL_VOLID      0x52500003
/* Cuts the open file at its read/write position (FatFs f_truncate): an ioctl2 on the file's own handle. Answers its own
 * code when it cut and a negated FatFs error when it could not; a driver without it answers something else. hidden.txt
 * is written in place through the handle its device was checked on, then cut to length through that handle, so
 * nothing after the check goes by path. */
#define BDM_IOCTL_TRUNCATE    0x52500004
/* Which volume an open file is on: an ioctl2 on the file's own handle, answering BDM_DEVCTL_VOLID's four u32 for the
 * volume the file was opened on, read from the device as that does. Answers its own code when it read them, and -ENXIO
 * once that volume is no longer mounted: FatFs refuses the handle then, and a stick mounted in its place has another
 * mount ID. hidden.txt on BDM is written only through a handle on the volume its slot was identified as. */
#define BDM_IOCTL_VOLID       0x52500005
/* Gives an empty open file its whole size at once, u64 bytes in one free piece, without writing them (FatFs f_expand):
 * an ioctl2 on the file's own handle. Answers its own code, or a negated FatFs error: FR_DENIED where no free piece is
 * that long, and for 4 GB or more on FAT32. For the virtual hard drive file (src/platform/drivefile.cpp). */
#define BDM_IOCTL_RESERVE     0x52500006
/* The menu's cover index (src/gfx/artindex.cpp): an ioctl2 on an open folder, for its next entries, two u32 each: the
 * FNV-1a hash of the name in upper case, and what open() takes as its mode to find that file at once (BDM_OPEN_AT and
 * the place of its entry). Without it every open reads the folder from the top, which takes seconds in an ART folder of
 * thousands of files. Answers its own code plus the number of entries, none at the end, or a negated FatFs error:
 * BDM_LIST_GONE (FR_INVALID_OBJECT) once the drive the folder was opened on is no longer mounted. */
#define BDM_IOCTL_LIST        0x52510000
#define BDM_LIST_GONE         9
#define BDM_OPEN_AT           0xA0000015
#define BDM_OPEN_AT_MASK      0xF000001F /* an entry is 32 bytes and an exFAT folder at most 256 MB */
typedef struct
{
    unsigned int version;
    unsigned int bytes;
} vmc_alloc_request_t;
#endif
