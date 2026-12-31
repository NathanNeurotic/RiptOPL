#include "vmc_alloc.h"
/*
 * fat_driver.c - USB Mass storage driver for PS2
 *
 * (C) 2004, Marek Olejnik (ole00@post.cz)
 * (C) 2004  Hermes (support for sector sizes from 512 to 4096 bytes)
 * (C) 2004  raipsu (fs_dopen, fs_dclose, fs_dread, fs_getstat implementation)
 *
 * FAT filesystem layer
 *
 * See the file LICENSE included with this distribution for licensing terms.
 */
//---------------------------------------------------------------------------
#include <errno.h>
#include <iomanX.h>
#include <stdio.h>

#include <sysclib.h>
#include <sysmem.h>
#include <thbase.h>
#include <thsemap.h>

#include <bdm.h>

#include <usbhdfsd-common.h>

#include "fs_driver.h"
#include "diskio.h" // disk_read: the volume identity reads the boot sector; disk_status: a handle's drive is gone

//#define DEBUG  //comment out this line when not debugging
#include "module_debug.h"

fatfs_fs_driver_mount_info fs_driver_mount_info[FF_VOLUMES];

#define FATFS_FS_DRIVER_MOUNT_INFO_MAX ((int)(sizeof(fs_driver_mount_info) / sizeof(fs_driver_mount_info[0])))

// Macros for defining the modified path on stack.
#define FATFS_FS_DRIVER_NAME_ALLOC_ON_STACK_DEFINITIONS(varname) \
    const char *modified_##varname;

#define FATFS_FS_DRIVER_NAME_ALLOC_ON_STACK_IMPLEMENTATION(varname, vol) \
    { \
        if ((vol) != 0) \
        { \
            int strlen_##varname; \
            char *modified_scope_##varname; \
            \
            strlen_##varname = strlen(varname); \
            modified_scope_##varname = __builtin_alloca(3 + strlen_##varname + 1); \
            modified_scope_##varname[0] = '0' + (vol); \
            modified_scope_##varname[1] = ':'; \
            modified_scope_##varname[2] = '/'; \
            memcpy((modified_scope_##varname) + 3, varname, strlen_##varname); \
            modified_scope_##varname[3 + strlen_##varname] = '\x00'; \
            modified_##varname = modified_scope_##varname; \
        } \
        else \
        { \
            modified_##varname = varname; \
        } \
    }



//---------------------------------------------------------------------------
static int _fs_lock_sema_id = -1;

//---------------------------------------------------------------------------
static int _fs_init_lock(void)
{
    iop_sema_t sp;

    M_DEBUG("%s\n", __func__);

    sp.initial = 1;
    sp.max     = 1;
    sp.option  = 0;
    sp.attr    = 0;
    if ((_fs_lock_sema_id = CreateSema(&sp)) < 0) {
        return (-1);
    }

    return (0);
}

//---------------------------------------------------------------------------
static void _fs_lock(void)
{
    //M_DEBUG("%s\n", __func__);

    WaitSema(_fs_lock_sema_id);
}

//---------------------------------------------------------------------------
static void _fs_unlock(void)
{
    //M_DEBUG("%s\n", __func__);

    SignalSema(_fs_lock_sema_id);
}

//---------------------------------------------------------------------------
static void fs_reset(void)
{
    M_DEBUG("%s\n", __func__);

    if (_fs_lock_sema_id >= 0)
        DeleteSema(_fs_lock_sema_id);

    _fs_init_lock();
}

static void fatfs_fs_driver_initialize_all_mount_info(void)
{
    int i;
    for (i = 0; i < FATFS_FS_DRIVER_MOUNT_INFO_MAX; i += 1) {
        memset(&(fs_driver_mount_info[i].fatfs), 0, sizeof(fs_driver_mount_info[i].fatfs));
        fs_driver_mount_info[i].mounted_bd = NULL;
    }
}

static int fatfs_fs_driver_find_mount_info_index_from_block_device(const struct block_device *bd)
{
    int i;
    for (i = 0; i < FATFS_FS_DRIVER_MOUNT_INFO_MAX; i += 1) {
        if (fs_driver_mount_info[i].mounted_bd == bd) {
            return i;
        }
    }
    return -1;
}

static int fatfs_fs_driver_find_mount_info_index_free(void)
{
    return fatfs_fs_driver_find_mount_info_index_from_block_device(NULL);
}

struct block_device *fatfs_fs_driver_get_mounted_bd_from_index(int mount_info_index)
{
    struct block_device *mounted_bd;
    if (mount_info_index < 0 || mount_info_index >= FATFS_FS_DRIVER_MOUNT_INFO_MAX) {
        return NULL;
    }
    mounted_bd = fs_driver_mount_info[mount_info_index].mounted_bd;
    return mounted_bd;
}

static FRESULT fatfs_fs_driver_mount_bd(int mount_info_index, struct block_device *bd)
{
    int ret;
    char mount_point[3];

    M_DEBUG("%s\n", __func__);

    mount_point[0] = '0' + mount_info_index;
    mount_point[1] = ':';
    mount_point[2] = '\x00';

    fs_driver_mount_info[mount_info_index].mounted_bd = bd;
    ret = f_mount(&(fs_driver_mount_info[mount_info_index].fatfs), mount_point, 1);
    if (ret != FR_OK) {
        fs_driver_mount_info[mount_info_index].mounted_bd = NULL;
    }
    return ret;
}

static void fatfs_fs_driver_unmount_bd(int mount_info_index)
{
    char mount_point[3];
    mount_point[0] = '0' + mount_info_index;
    mount_point[1] = ':';
    mount_point[2] = '\x00';

    f_unmount(mount_point);
    fs_driver_mount_info[mount_info_index].mounted_bd = NULL;
}

static void fatfs_fs_driver_stop_single_bd(int mount_info_index)
{
    struct block_device *mounted_bd;

    mounted_bd = fatfs_fs_driver_get_mounted_bd_from_index(mount_info_index);
    if (mounted_bd != NULL) {
        fatfs_fs_driver_unmount_bd(mount_info_index);
        mounted_bd->stop(mounted_bd);
    }
}

static void fatfs_fs_driver_stop_all_bd(void)
{
    int i;
    for (i = 0; i < FATFS_FS_DRIVER_MOUNT_INFO_MAX; i += 1) {
        fatfs_fs_driver_stop_single_bd(i);
    }
}

// Pool of dynamically-registered iop_device_t instances, one per unique bd->path value.
// "mass" is always registered separately; this pool handles all other path values.
#define FS_MAX_TYPED_DRIVERS 8
static iop_device_t fs_typed_drivers[FS_MAX_TYPED_DRIVERS];
static char         fs_typed_driver_names[FS_MAX_TYPED_DRIVERS][16];
static int          fs_typed_driver_count = 0;

// Forward declaration for the shared ops table used by all typed drivers.
static iop_device_ops_t fs_functarray;

// Ensures an iop_device_t named `path` is registered with iomanX.
// No-op if already registered or if the pool is exhausted.
static void fs_ensure_typed_driver(const char *path)
{
    int i;

    if (path == NULL || strcmp(path, "mass") == 0)
        return;

    for (i = 0; i < fs_typed_driver_count; i++) {
        if (strcmp(fs_typed_driver_names[i], path) == 0)
            return; // already registered
    }

    if (fs_typed_driver_count >= FS_MAX_TYPED_DRIVERS) {
        M_DEBUG("fs_ensure_typed_driver: pool exhausted, cannot register '%s'\n", path);
        return;
    }

    i = fs_typed_driver_count;
    strncpy(fs_typed_driver_names[i], path, sizeof(fs_typed_driver_names[i]) - 1);
    fs_typed_driver_names[i][sizeof(fs_typed_driver_names[i]) - 1] = '\0';

    fs_typed_drivers[i].name    = fs_typed_driver_names[i];
    fs_typed_drivers[i].type    = IOP_DT_FS | IOP_DT_FSEXT;
    fs_typed_drivers[i].version = 2;
    fs_typed_drivers[i].desc    = "FATFS driver";
    fs_typed_drivers[i].ops     = &fs_functarray;

    DelDrv(fs_typed_driver_names[i]);
    if (AddDrv(&fs_typed_drivers[i]) == 0) {
        M_DEBUG("fs_ensure_typed_driver: registered '%s'\n", path);
        fs_typed_driver_count++;
    }
}

// Maps (iomanX driver name, unit) to a FatFs volume index (mount_info_index).
// "mass" uses global connection order for full backward compatibility.
// Any other name matches bd->path of mounted devices.
// Returns -1 if no matching mounted volume is found.
static int fs_driver_resolve_volume(const char *driver_name, int unit)
{
    int i, count;

    if (strcmp(driver_name, "mass") == 0) {
        if (unit >= 0 && unit < FATFS_FS_DRIVER_MOUNT_INFO_MAX)
            return unit;
        return -1;
    }

    count = 0;
    for (i = 0; i < FATFS_FS_DRIVER_MOUNT_INFO_MAX; i++) {
        struct block_device *bd = fs_driver_mount_info[i].mounted_bd;
        if (bd != NULL && bd->path != NULL && strcmp(bd->path, driver_name) == 0) {
            if (count == unit)
                return i;
            count++;
        }
    }
    return -1;
}

int connect_bd(struct block_device *bd)
{
    int mount_info_index;

    M_DEBUG("%s\n", __func__);

    // Dynamically register a typed iop_device_t for this device's path prefix.
    fs_ensure_typed_driver(bd->path);

    _fs_lock();
    mount_info_index = fatfs_fs_driver_find_mount_info_index_free();
    if (mount_info_index != -1) {
        M_DEBUG("connect_bd: trying to mount to index %d\n", mount_info_index);
        if (fatfs_fs_driver_mount_bd(mount_info_index, bd) == FR_OK) {
            _fs_unlock();
            return 0;
        }
    }
    _fs_unlock();
    M_DEBUG("connect_bd: failed to mount device\n");
    return -1;
}

void disconnect_bd(struct block_device *bd)
{
    int mount_info_index;

    _fs_lock();
    mount_info_index = fatfs_fs_driver_find_mount_info_index_from_block_device(bd);
    if (mount_info_index != -1) {
        fatfs_fs_driver_unmount_bd(mount_info_index);
    }
    _fs_unlock();
}

//---------------------------------------------------------------------------

#define MAX_FILES 128
static FIL fil_structures[MAX_FILES];

#define MAX_DIRS 16
static DIR dir_structures[MAX_DIRS];

static FIL *fs_find_free_fil_structure(void)
{
    int i;

    M_DEBUG("%s\n", __func__);

    for (i = 0; i < MAX_FILES; i++) {
        if (fil_structures[i].obj.fs == NULL) {
            return &fil_structures[i];
        }
    }
    return NULL;
}

static DIR *fs_find_free_dir_structure(void)
{
    int i;

    M_DEBUG("%s\n", __func__);

    for (i = 0; i < MAX_DIRS; i++) {
        if (dir_structures[i].obj.fs == NULL) {
            return &dir_structures[i];
        }
    }
    return NULL;
}

//---------------------------------------------------------------------------
static int fs_open(iop_file_t *fd, const char *name, int flags, int mode)
{
    M_DEBUG("%s: %s flags=%X mode=%X\n", __func__, name, flags, mode);

    int ret;
    int vol;
    BYTE f_mode = FA_OPEN_EXISTING;
    FATFS_FS_DRIVER_NAME_ALLOC_ON_STACK_DEFINITIONS(name);

    vol = fs_driver_resolve_volume(fd->device->name, fd->unit);
    if (vol < 0)
        return -ENXIO;

    FATFS_FS_DRIVER_NAME_ALLOC_ON_STACK_IMPLEMENTATION(name, vol);

    _fs_lock();

    // check if the slot is free
    fd->privdata = fs_find_free_fil_structure();
    if (fd->privdata == NULL) {
        _fs_unlock();
        return -EMFILE;
    }

    // translate mode
    if (flags & O_RDONLY)
        f_mode |= FA_READ;
    if (flags & O_WRONLY)
        f_mode |= FA_WRITE;
    if (flags & O_CREAT)
        f_mode |= FA_OPEN_ALWAYS;
    if (flags & O_TRUNC)
        f_mode |= FA_CREATE_ALWAYS;
    if (flags & O_APPEND)
        f_mode |= FA_OPEN_APPEND;

    if ((flags & (O_CREAT | FIO_O_EXCL)) == (O_CREAT | FIO_O_EXCL))
        f_mode = (f_mode & (FA_READ | FA_WRITE)) | FA_CREATE_NEW;

    // RiptOPL: the menu may know where the file is in its folder (BDM_IOCTL_LIST). Not found from there on, it is
    // looked for from the top: the folder has changed since.
    ff_find_from = (f_mode == FA_READ && (mode & BDM_OPEN_AT_MASK) == BDM_OPEN_AT) ? mode & ~BDM_OPEN_AT_MASK : 0;
    ret = f_open(fd->privdata, modified_name, f_mode);
    if (ret != FR_OK && ff_find_from != 0) {
        ff_find_from = 0;
        ret = f_open(fd->privdata, modified_name, f_mode);
    }
    ff_find_from = 0;

    if (ret != FR_OK) {
        fd->privdata = NULL;
        ret          = -ret;
    } else {
        ret = 1;
    }

    _fs_unlock();
    return ret;
}

//---------------------------------------------------------------------------
static int fs_close(iop_file_t *fd)
{
    M_DEBUG("%s\n", __func__);

    int ret = FR_OK;

    _fs_lock();

    if (fd->privdata) {
        ret = f_close(fd->privdata);
        fd->privdata = NULL;
    }

    _fs_unlock();
    return -ret;
}

//---------------------------------------------------------------------------

s64 fs_lseek64(iop_file_t *fd, s64 offset, int whence)
{
    M_DEBUG("%s\n", __func__);

    int res;

    if (fd->privdata == NULL)
        return -ENOENT;

    _fs_lock();

    FIL *file = (FIL *)(fd->privdata);

    FSIZE_t off = offset;

    switch (whence) {
        case SEEK_CUR:
            off += file->fptr;
            break;
        case SEEK_END:
            off = file->obj.objsize + offset;
            break;
    }

    res = f_lseek(file, off);

    _fs_unlock();
    return (res == FR_OK) ? (s64)(file->fptr) : -res;
}

static int fs_lseek(iop_file_t *fd, int offset, int whence)
{
    return fs_lseek64(fd, (s64)offset, whence);
}

//---------------------------------------------------------------------------
static int fs_write(iop_file_t *fd, void *buffer, int size)
{
    M_DEBUG("%s\n", __func__);

    int ret;
    UINT bw;

    if (fd->privdata == NULL)
        return -ENOENT;

    _fs_lock();

    ret = f_write(fd->privdata, buffer, size, &bw);

    _fs_unlock();
    return (ret == FR_OK) ? bw : 0;
}

//---------------------------------------------------------------------------
static int fs_read(iop_file_t *fd, void *buffer, int size)
{
    M_DEBUG("%s\n", __func__);

    int ret;
    UINT br;

    if (fd->privdata == NULL)
        return -ENOENT;

    _fs_lock();

    ret = f_read(fd->privdata, buffer, size, &br);

    _fs_unlock();
    // RiptOPL: only a successful zero-byte read is EOF. Preserve the driver's raw FRESULT convention.
    return (ret == FR_OK) ? (int)br : -ret;
}

//---------------------------------------------------------------------------
static int fs_remove(iop_file_t *fd, const char *name)
{
    M_DEBUG("%s\n", __func__);

    int ret;
    int vol;
    FATFS_FS_DRIVER_NAME_ALLOC_ON_STACK_DEFINITIONS(name);

    vol = fs_driver_resolve_volume(fd->device->name, fd->unit);
    if (vol < 0)
        return -ENXIO;

    FATFS_FS_DRIVER_NAME_ALLOC_ON_STACK_IMPLEMENTATION(name, vol);

    _fs_lock();

    ret = f_unlink(modified_name);

    _fs_unlock();
    return -ret;
}

//---------------------------------------------------------------------------
static int fs_mkdir(iop_file_t *fd, const char *name, int mode)
{
    M_DEBUG("%s\n", __func__);

    int ret;
    int vol;
    FATFS_FS_DRIVER_NAME_ALLOC_ON_STACK_DEFINITIONS(name);

    (void)mode;

    vol = fs_driver_resolve_volume(fd->device->name, fd->unit);
    if (vol < 0)
        return -ENXIO;

    FATFS_FS_DRIVER_NAME_ALLOC_ON_STACK_IMPLEMENTATION(name, vol);

    _fs_lock();

    ret = f_mkdir(modified_name);

    _fs_unlock();
    return -ret;
}

//---------------------------------------------------------------------------
static int fs_dopen(iop_file_t *fd, const char *name)
{
    M_DEBUG("%s: unit %d name %s\n", __func__, fd->unit, name);

    int ret;
    int vol;
    FATFS_FS_DRIVER_NAME_ALLOC_ON_STACK_DEFINITIONS(name);

    vol = fs_driver_resolve_volume(fd->device->name, fd->unit);
    if (vol < 0)
        return -ENXIO;

    FATFS_FS_DRIVER_NAME_ALLOC_ON_STACK_IMPLEMENTATION(name, vol);

    _fs_lock();

    // check if the slot is free
    fd->privdata = fs_find_free_dir_structure();
    if (fd->privdata == NULL) {
        _fs_unlock();
        return -EMFILE;
    }

    ret = f_opendir(fd->privdata, modified_name);

    if (ret != FR_OK) {
        fd->privdata = NULL;
        ret          = -ret;
    }

    _fs_unlock();
    return ret;
}

//---------------------------------------------------------------------------
static int fs_dclose(iop_file_t *fd)
{
    M_DEBUG("%s\n", __func__);

    int ret = ENOENT;

    _fs_lock();

    if (fd->privdata) {
        ret = f_closedir(fd->privdata);
        ((DIR *)fd->privdata)->obj.fs = NULL; // RiptOPL: FatFs keeps it if the drive is gone, and the structure stays taken
        fd->privdata = NULL;
    }

    _fs_unlock();
    return -ret;
}

//--------------------------------------------------------------------------

static void fileInfoToStat(FILINFO *fno, iox_stat_t *stat)
{
    WORD fdate = fno->fdate;
    WORD ftime = fno->ftime;
    unsigned char stime[8];
    u16 year;

    stat->attr           = 0777;
    stat->size           = (unsigned int)(fno->fsize);
    stat->hisize         = (unsigned int)(fno->fsize>>32);

    stat->mode = FIO_S_IROTH | FIO_S_IXOTH;
    if (fno->fattrib & AM_DIR) {
        stat->mode |= FIO_S_IFDIR;
    } else {
        stat->mode |= FIO_S_IFREG;
    }
    if (!(fno->fattrib & AM_RDO)) {
        stat->mode |= FIO_S_IWOTH;
    }

    // Since the VFAT file system does not support timezones, the timezone offset will not be applied.
    // exFAT does support timezones, but the feature is not used/exposed in the FatFs library.
    // Thus, conversion to/from JST may be incorrect.
    // For simplicity's sake, the timezone is not read from the system configuration and timezone conversion is not done.

    stime[0] = 0; // Padding

    stime[4] = (fdate & 31); // Day
    stime[5] = (fdate >> 5) & 15; // Month

    year = (fdate >> 9) + 1980;
    stime[6] = year & 0xff; // Year (low bits)
    stime[7] = (year >> 8) & 0xff; // Year (high bits)

    stime[3] = (ftime >> 11); // Hours
    stime[2] = (ftime >> 5) & 63; // Minutes
    stime[1] = (ftime << 1) & 31; // Seconds (multiplied by 2)

    memcpy(stat->ctime, stime, sizeof(stime));
    memcpy(stat->atime, stime, sizeof(stime));
    memcpy(stat->mtime, stime, sizeof(stime));
}

//---------------------------------------------------------------------------
static int fs_dread(iop_file_t *fd, iox_dirent_t *buffer)
{
    M_DEBUG("%s\n", __func__);

    int ret;
    FILINFO fno;

    if (fd->privdata == NULL)
        return -ENOENT;

    _fs_lock();

    ret = f_readdir(fd->privdata, &fno);

    if (ret == FR_OK && fno.fname[0]) {
        strncpy(buffer->name, fno.fname, sizeof(buffer->name) - 1);
        buffer->name[sizeof(buffer->name) - 1] = '\0'; // RiptOPL: a 255-byte name left no terminator
        fileInfoToStat(&fno, &(buffer->stat));
        ret = 1;
    } else {
        // RiptOPL: an incomplete directory walk must not be reported as a clean EOF.
        ret = (ret == FR_OK) ? 0 : -ret;
    }

    _fs_unlock();
    return ret;
}

//---------------------------------------------------------------------------
static int fs_getstat(iop_file_t *fd, const char *name, iox_stat_t *stat)
{
    M_DEBUG("%s: unit %d name %s\n", __func__, fd->unit, name);

    int ret;
    int vol;
    FILINFO fno;
    FATFS_FS_DRIVER_NAME_ALLOC_ON_STACK_DEFINITIONS(name);

    vol = fs_driver_resolve_volume(fd->device->name, fd->unit);
    if (vol < 0)
        return -ENXIO;

    // FatFs f_stat doesn't handle the root directory, so we'll handle this case ourselves.
    {
        const char *name_no_leading_slash = name;
        while (*name_no_leading_slash == '/') {
            name_no_leading_slash += 1;
        }
        if ((strcmp(name_no_leading_slash, "") == 0) || (strcmp(name_no_leading_slash, ".") == 0)) {
            if (fatfs_fs_driver_get_mounted_bd_from_index(vol) == NULL) {
                return -ENXIO;
            }
            // Return data indicating that it is a directory.
            memset(stat, 0, sizeof(*stat));
            stat->mode = FIO_S_IROTH | FIO_S_IWOTH | FIO_S_IXOTH | FIO_S_IFDIR;
            return 0;
        }
    }

    FATFS_FS_DRIVER_NAME_ALLOC_ON_STACK_IMPLEMENTATION(name, vol);

    _fs_lock();

    ret = f_stat(modified_name, &fno);

    if (ret == FR_OK) {
        fileInfoToStat(&fno, stat);
    } else {
        ret = -ret;
    }

    _fs_unlock();
    return ret;
}

static int get_frag_list(FIL *file, void *rdata, unsigned int rdatalen)
{
    bd_fragment_t *f = (bd_fragment_t *)rdata;
    int iMaxFragments = rdatalen / sizeof(bd_fragment_t);
    int iFragCount = 0;
    FATFS *fs;
    struct block_device *bd;
    u64 clusters, clusterBytes, visited;
    DWORD iClusterStart;
    int hasBackwardLink = 0;

    // Answers: the number of fragments, 0 for an empty file, or
    //   -EIO      the drive did not answer a read of the allocation table (transport or media),
    //   -EBADMSG  the table does not describe this file: a free, bad or out-of-range cluster in
    //             its chain, a cycle within the file, an early end, or a file bigger than the volume,
    //   -EOVERFLOW, -EINVAL, -ENODEV as before.
    // Only -EIO means a read failed; the others are about what the table says, so a screen that
    // shows the number tells a flaky drive from a damaged file system.
    if (file == NULL || file->obj.fs == NULL || (rdata == NULL && rdatalen != 0))
        return -EINVAL;
    fs = file->obj.fs;
    if (fs->csize == 0 || fs->n_fatent <= 2)
        return -EBADMSG;
    if (file->obj.objsize == 0)
        return 0;

#if FF_MAX_SS != FF_MIN_SS
    clusterBytes = (u64)fs->csize * fs->ssize;
#else
    clusterBytes = (u64)fs->csize * FF_MAX_SS;
#endif
    if (clusterBytes == 0)
        return -EBADMSG;
    clusters = (file->obj.objsize - 1) / clusterBytes + 1;
    if (clusters > fs->n_fatent - 2)
        return -EBADMSG;

    switch (fs->fs_type) {
        case FS_FAT12:
        case FS_FAT16:
        case FS_FAT32:
#if FF_FS_EXFAT
        case FS_EXFAT:
#endif
            break;
        default:
            return -EINVAL;
    }

    bd = fatfs_fs_driver_get_mounted_bd_from_index(fs->pdrv);
    if (bd == NULL)
        return -ENODEV;

    iClusterStart = file->obj.sclust;
    DWORD iClusterCurrent = iClusterStart;

#if FF_FS_EXFAT
    // An exFAT file flagged contiguous (no FAT chain) is one fragment by definition; walking it
    // cluster by cluster costs about 0.2 s per GiB on the IOP for the same answer.
    if (fs->fs_type == FS_EXFAT && file->obj.stat == 2) {
        if (iClusterStart < 2 || iClusterStart >= fs->n_fatent || clusters > fs->n_fatent - iClusterStart)
            return -EBADMSG;
        u64 count = clusters * fs->csize;
        if (count > 0xFFFFFFFF)
            return -EOVERFLOW;
        if (iMaxFragments > 0) {
            f[0].sector = clst2sect(fs, iClusterStart) + bd->sectorOffset;
            f[0].count = count;
        }
        return 1;
    }
#endif

    // The file length bounds traversal even for a cyclic/corrupt FAT chain.
    for (visited = 0; visited < clusters; visited++) {
        if (iClusterCurrent < 2 || iClusterCurrent >= fs->n_fatent)
            return -EBADMSG;
        // FatFs stops at the file size. Ignore FAT links beyond the data being mapped.
        const int lastCluster = visited + 1 == clusters;
        DWORD iClusterNext = 0;
        if (!lastCluster) {
            iClusterNext = get_fat(&file->obj, iClusterCurrent);
            // FatFs answers 0xFFFFFFFF when the sector read failed, 1 for an internal error; 0 is a free cluster.
            if (iClusterNext == 0xFFFFFFFF)
                return -EIO;
            if (iClusterNext < 2 || iClusterNext >= fs->n_fatent)
                return -EBADMSG; // free, premature end, bad cluster, or invalid cluster number
            hasBackwardLink |= iClusterNext <= iClusterCurrent;
        }

        if (lastCluster || iClusterNext != iClusterCurrent + 1) {
            // Fragment or file end
            M_DEBUG("fragment: %uc - %uc + 1\n", iClusterStart, iClusterCurrent + 1);
            if (iFragCount < iMaxFragments) {
                u64 sector = clst2sect(fs, iClusterStart) + bd->sectorOffset;
                u64 count = (u64)(iClusterCurrent - iClusterStart + 1) * fs->csize;
                if (count > 0xFFFFFFFF)
                    return -EOVERFLOW;
                f[iFragCount].sector = sector;
                f[iFragCount].count = count;
                DEBUG_U64_2XU32(sector);
                M_DEBUG(" - sectors: 0x%08x%08x count %u\n", sector_u32[1], sector_u32[0], f[iFragCount].count);
            }
            if (iFragCount == 0x7FFFFFFF)
                return -EOVERFLOW;
            iFragCount++;
            iClusterStart = iClusterNext;
        }
        if (lastCluster)
            break;
        iClusterCurrent = iClusterNext;
    }

    // A cycle in the mapped prefix means the last cluster already appeared there.
    // Check that prefix only for chains which loop back or jump to a lower cluster.
    // This uses bounded memory even when the caller supplied no extent buffer.
    if (hasBackwardLink) {
        DWORD cluster = file->obj.sclust;
        for (visited = 1; visited < clusters; visited++) {
            if (cluster == iClusterCurrent)
                return -EBADMSG;
            if (visited + 1 == clusters)
                break;
            cluster = get_fat(&file->obj, cluster);
            if (cluster == 0xFFFFFFFF)
                return -EIO;
            if (cluster < 2 || cluster >= fs->n_fatent)
                return -EBADMSG;
        }
    }

    return iFragCount;
}

//---------------------------------------------------------------------------
/* Academic Free License 2.0. Called under the BDM filesystem lock. */
static int vmc_allocate_contiguous(FIL *file, const vmc_alloc_request_t *request, int reserve)
{
    bd_fragment_t extent;
    u64 sectors;
    FRESULT result;
    if (request->version != VMC_ALLOC_V1 ||
        (request->bytes != 8 * 1048576U && request->bytes != 16 * 1048576U &&
         request->bytes != 32 * 1048576U && request->bytes != 64 * 1048576U))
        return -EINVAL;
    if (file->obj.fs == NULL || !(file->flag & FA_WRITE) ||
        (file->obj.fs->fs_type != FS_FAT12 && file->obj.fs->fs_type != FS_FAT16 &&
         file->obj.fs->fs_type != FS_FAT32 && file->obj.fs->fs_type != FS_EXFAT))
        return -EINVAL;
#if FF_MAX_SS != FF_MIN_SS
    if (file->obj.fs->ssize != 512)
        return -EINVAL;
#else
    if (FF_MAX_SS != 512)
        return -EINVAL;
#endif
    if (reserve) {
        if (file->obj.objsize != 0 || file->fptr != 0)
            return -EEXIST;
        result = f_expand(file, request->bytes, 1);
        if (result != FR_OK)
            return result == FR_DENIED ? -ENOSPC : -EIO;
    }
    if (file->obj.objsize != request->bytes || f_sync(file) != FR_OK)
        return -EIO;
    memset(&extent, 0, sizeof(extent));
    if (get_frag_list(file, &extent, sizeof(extent)) != 1)
        return -EIO;
    sectors = request->bytes / 512U;
    // RiptOPL: no 32-bit sector limit. mcemu and the in-game drivers take 64-bit sectors; the launch checks reach.
    if (extent.count < sectors)
        return -EOVERFLOW;
    return VMC_ALLOC_V1;
}

// A volume's identity (RiptOPL): its boot sector's serial number with the FatFs type, cluster count and first sector,
// four u32 into buf. Read from the device each time, so a stick swapped in the same unit answers its own serial. The
// buffer goes straight to the block driver, whose DMA wants it aligned: only MX4SIO bounces one that is not.
// BDM_DEVCTL_VOLID asks it for a unit's volume and BDM_IOCTL_VOLID for an open file's, both under _fs_lock.
static int fs_volume_id(FATFS *vfs, void *buf, unsigned int buflen)
{
    static BYTE boot[FF_MAX_SS] __attribute__((aligned(64)));
    unsigned int *o = (unsigned int *)buf;
    if (buf == NULL || buflen < 16)
        return -EINVAL;
    if (disk_read(vfs->pdrv, boot, vfs->volbase, 1) != RES_OK)
        return -EIO;
    // BPB_VolIDEx (exFAT), BS_VolID32 (FAT32) or BS_VolID (FAT12/16).
    const int at = vfs->fs_type == FS_EXFAT ? 100 : vfs->fs_type == FS_FAT32 ? 67 : 39;
    o[0] = (unsigned int)boot[at] | (unsigned int)boot[at + 1] << 8 | (unsigned int)boot[at + 2] << 16 |
           (unsigned int)boot[at + 3] << 24;
    o[1] = vfs->fs_type;
    o[2] = vfs->n_fatent;
    o[3] = (unsigned int)vfs->volbase;
    return 0;
}

int fs_ioctl2(iop_file_t *fd, int cmd, void *data, unsigned int datalen, void *rdata, unsigned int rdatalen)
{
    M_DEBUG("%s cmd=%d\n", __func__, cmd);

    int ret   = 0;
    FIL *file = ((FIL *)(fd->privdata));

    (void)data;
    (void)datalen;

    if (file == NULL)
        return -ENXIO;

    _fs_lock();

    switch (cmd) {
        case VMC_ALLOC_RESERVE:
        case VMC_ALLOC_VERIFY: {
            vmc_alloc_request_t request;
            if (!(fd->mode & FIO_O_EXCL) || data == NULL || datalen != sizeof(request)) {
                ret = -EINVAL;
                break;
            }
            memcpy(&request, data, sizeof(request));
            ret = vmc_allocate_contiguous(file, &request, cmd == VMC_ALLOC_RESERVE);
            break;
        }
        case BDM_IOCTL_TRUNCATE: // RiptOPL: cut the file at its position, through its own handle (vmc_alloc.h)
            ret = f_truncate(file);
            ret = (ret == FR_OK) ? BDM_IOCTL_TRUNCATE : -ret;
            break;
        case BDM_IOCTL_RESERVE: // RiptOPL: the whole file in one free piece, nothing written (vmc_alloc.h)
            if (data == NULL || datalen != sizeof(u64) || file->obj.fs == NULL) {
                ret = -EINVAL;
                break;
            }
            file->obj.fs->last_clst = 0; // look from the start: f_expand never finds a run across its starting point
            ret = f_expand(file, *(u64 *)data, 1);
            if (ret == FR_OK)
                ret = f_sync(file);
            ret = (ret == FR_OK) ? BDM_IOCTL_RESERVE : -ret;
            break;
        case BDM_IOCTL_VOLID: { // RiptOPL: the volume this file was opened on (vmc_alloc.h)
            FATFS *vfs = file->obj.fs;
            // FatFs's validate(), static in ff.c: the mount the file was opened on still stands. A stick mounted in its
            // place has another mount ID; one pulled is unmounted, or leaves its drive with no block device behind it.
            if (vfs == NULL || vfs->fs_type == 0 || file->obj.id != vfs->id || (disk_status(vfs->pdrv) & STA_NOINIT)) {
                ret = -ENXIO;
                break;
            }
            ret = fs_volume_id(vfs, rdata, rdatalen);
            if (ret == 0)
                ret = BDM_IOCTL_VOLID;
            break;
        }
        case BDM_IOCTL_LIST: { // RiptOPL: an open folder's next entries (vmc_alloc.h)
            static FILINFO fno;
            DIR *dir = (DIR *)file;
            u32 *out = rdata;
            unsigned int n;
            if (!(fd->mode & FIO_O_DIROPEN)) {
                ret = -EINVAL;
                break;
            }
            for (n = 0; (n + 1) * 8 <= rdatalen; n++) {
                u32 hash = 2166136261u;
                const char *s;
                out[n * 2 + 1] = BDM_OPEN_AT | dir->dptr;
                ret = f_readdir(dir, &fno);
                if (ret != FR_OK || fno.fname[0] == '\0')
                    break;
                for (s = fno.fname; *s; s++)
                    hash = (hash ^ (u8)(*s >= 'a' && *s <= 'z' ? *s - 32 : *s)) * 16777619u;
                out[n * 2] = hash;
            }
            ret = (ret == FR_OK) ? (int)(BDM_IOCTL_LIST + n) : -ret;
            break;
        }
        case USBMASS_IOCTL_RENAME:
            // TODO
            // f_rename() requires two string parameters (newpath, oldpath)
            // figure out how to get the path from the current entry object
            ret = -ENOENT;
            break;
        case USBMASS_IOCTL_GET_CLUSTER:
            ret = file->obj.sclust;
            break;
        case USBMASS_IOCTL_GET_LBA:
            // Check for a return buffer and copy the 64bit LBA. If no buffer is provided return an error.
            if (rdata == NULL || rdatalen < sizeof(u64))
            {
                ret = -EINVAL;
                break;
            }

            // Get the block device backing the file so we can get the starting LBA of the file system.
            struct block_device* bd = fatfs_fs_driver_get_mounted_bd_from_index(file->obj.fs->pdrv);
            if (bd == NULL) {
                ret = -ENXIO;
                break;
            }
            
            *(u64*)rdata = clst2sect(file->obj.fs, file->obj.sclust) + bd->sectorOffset;
            ret = 0;
            break;
        case USBMASS_IOCTL_GET_DRIVERNAME: {
            struct block_device *mounted_bd = fatfs_fs_driver_get_mounted_bd_from_index(file->obj.fs->pdrv);
            ret = (mounted_bd == NULL) ? -ENXIO : *(int *)(mounted_bd->name);

            // Check for a return buffer and copy the whole name.
            // RiptOPL: the SDK copied from mounted_bd even when it was NULL (an IOP fault for "mass"
            // units whose device has gone away).
            if (rdata != NULL && mounted_bd != NULL)
                strncpy(rdata, mounted_bd->name, rdatalen);
            break;
        }
        case USBMASS_IOCTL_CHECK_CHAIN:
            ret = get_frag_list(file, NULL, 0);
            if (ret >= 0)
                ret = ret == 1 ? 1 : 0;
            break;
        case USBMASS_IOCTL_GET_FRAGLIST:
            ret = get_frag_list(file, rdata, rdatalen);
            break;
        case USBMASS_IOCTL_GET_DEVICE_NUMBER:
        {
            // Check for a return buffer and copy the device number. If no buffer is provided return an error.
            if (rdata == NULL || rdatalen < sizeof(u32))
            {
                ret = -EINVAL;
                break;
            }

            struct block_device* bd = fatfs_fs_driver_get_mounted_bd_from_index(file->obj.fs->pdrv);
            if (bd == NULL)
                ret = -ENXIO;
            else
            {
                *(u32*)rdata = bd->devNr;
                ret = 0;
            }
            break;
        }
        default:
            break;
    }

    _fs_unlock();
    return ret;
}

//---------------------------------------------------------------------------
int fs_ioctl(iop_file_t *fd, int cmd, void *data)
{
    return fs_ioctl2(fd, cmd, data, 1024, NULL, 0);
}

int fs_rename(iop_file_t *fd, const char *path, const char *newpath)
{
    M_DEBUG("%s\n", __func__);

    int ret;
    int vol;
    FATFS_FS_DRIVER_NAME_ALLOC_ON_STACK_DEFINITIONS(path);
    FATFS_FS_DRIVER_NAME_ALLOC_ON_STACK_DEFINITIONS(newpath);

    vol = fs_driver_resolve_volume(fd->device->name, fd->unit);
    if (vol < 0)
        return -ENXIO;

    FATFS_FS_DRIVER_NAME_ALLOC_ON_STACK_IMPLEMENTATION(path, vol);
    FATFS_FS_DRIVER_NAME_ALLOC_ON_STACK_IMPLEMENTATION(newpath, vol);

    // If old and new path are the same, no need to do anything
    if (strcmp(modified_path, modified_newpath) == 0) {
        return 0;
    }

    _fs_lock();

    ret = f_rename(modified_path, modified_newpath);

    _fs_unlock();
    return -ret;
}

static int fs_devctl(iop_file_t *fd, const char *name, int cmd, void *arg, unsigned int arglen, void *buf, unsigned int buflen)
{
    int ret;

    (void)name;
    (void)arg;
    (void)arglen;
    (void)buf;
    (void)buflen;

    _fs_lock();


    switch (cmd) {
        case VMC_ALLOC_CAPS:
            ret = VMC_ALLOC_V1;
            break;
        // Drive Status: free/total clusters, cluster bytes, format (ported from RIPPS2 build 114, akilluminati47).
        // RiptOPL: clusters, not KB. KB in 32 bits stops at 4 TB, so an 8 TB drive showed 3.9 TB.
        case BDM_DEVCTL_VOLINFO: {
            int vol = fs_driver_resolve_volume(fd->device->name, fd->unit);
            char root[3] = {0, ':', 0};
            DWORD nclst = 0;
            FATFS *vfs = NULL;
            unsigned int *o = (unsigned int *)buf;
            if (vol < 0 || vol > 9 || buf == NULL || buflen < 16) {
                ret = -EINVAL;
                break;
            }
            root[0] = (char)('0' + vol);
            if (f_getfree(root, &nclst, &vfs) != FR_OK || vfs == NULL) {
                ret = -EIO;
                break;
            }
            o[0] = nclst;
            o[1] = vfs->n_fatent - 2;
#if FF_MAX_SS != FF_MIN_SS
            o[2] = (unsigned int)vfs->csize * vfs->ssize;
#else
            o[2] = (unsigned int)vfs->csize * FF_MAX_SS;
#endif
            o[3] = vfs->fs_type;
            ret = 0;
            break;
        }
        // The volume's identity (RiptOPL, fs_volume_id): which volume a unit holds.
        case BDM_DEVCTL_VOLID: {
            int vol = fs_driver_resolve_volume(fd->device->name, fd->unit);
            if (vol < 0 || vol >= FATFS_FS_DRIVER_MOUNT_INFO_MAX) {
                ret = -EINVAL;
                break;
            }
            FATFS *vfs = &fs_driver_mount_info[vol].fatfs;
            if (fs_driver_mount_info[vol].mounted_bd == NULL || vfs->fs_type == 0) {
                ret = -ENXIO;
                break;
            }
            ret = fs_volume_id(vfs, buf, buflen);
            break;
        }
        case USBMASS_DEVCTL_STOP_UNIT: {
            fatfs_fs_driver_stop_all_bd();
            ret        = FR_OK;
            break;
        }
        case USBMASS_DEVCTL_STOP_ALL: {
            int vol = fs_driver_resolve_volume(fd->device->name, fd->unit);
            if (vol >= 0)
                fatfs_fs_driver_stop_single_bd(vol);
            ret = FR_OK;
            break;
        }
        default: {
            ret = -ENXIO;
            break;
        }
    }

    _fs_unlock();

    return ret;
}

IOMANX_RETURN_VALUE_IMPL(0);
IOMANX_RETURN_VALUE_IMPL(EIO);

static iop_device_ops_t fs_functarray = {
    IOMANX_RETURN_VALUE(0), // init
    IOMANX_RETURN_VALUE(0), // deinit
    IOMANX_RETURN_VALUE(EIO), // format
    &fs_open, // open
    &fs_close, // close
    &fs_read, // read
    &fs_write, // write
    &fs_lseek, // lseek
    &fs_ioctl, // ioctl
    &fs_remove, // remove
    &fs_mkdir, // mkdir
    &fs_remove, // rmdir
    &fs_dopen, // dopen
    &fs_dclose, // dclose
    &fs_dread, // dread
    &fs_getstat, // getstat
    IOMANX_RETURN_VALUE(EIO), // chstat
    &fs_rename, // rename
    IOMANX_RETURN_VALUE(EIO), // chdir
    IOMANX_RETURN_VALUE(EIO), // sync
    IOMANX_RETURN_VALUE(EIO), // mount
    IOMANX_RETURN_VALUE(EIO), // umount
    &fs_lseek64, // lseek64
    &fs_devctl, // devctl
    IOMANX_RETURN_VALUE(EIO), // symlink
    IOMANX_RETURN_VALUE(EIO), // readlink
    &fs_ioctl2, // ioctl2
};
static iop_device_t fs_driver = {
    "mass",
    IOP_DT_FS | IOP_DT_FSEXT,
    2,
    "FATFS driver",
    &fs_functarray,
};

/* init file system driver */
int InitFS(void)
{
    M_DEBUG("%s\n", __func__);

    fs_reset();
    fatfs_fs_driver_initialize_all_mount_info();
    fs_typed_driver_count = 0;

    DelDrv(fs_driver.name);
    return (AddDrv(&fs_driver) == 0 ? 0 : -1);
}
