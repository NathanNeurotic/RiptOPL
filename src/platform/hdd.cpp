#include "include/opl.h"
#include "include/hdd.h"
#include "include/hdl_layout.h"
#include "include/ioman.h"
#include "include/hddsupport.h"
#include "include/diaglog.h"

#define NEWLIB_PORT_AWARE
#include <fileXio_rpc.h>

typedef hdl_layout_header_t hdl_apa_header;

constexpr int HDL_GAME_DATA_OFFSET = 0x100000; // Sector 0x800 in the extended attribute area.
constexpr int HDL_FS_MAGIC = 0x1337;

u8 IOBuffer[2048] ALIGNED(64); // one sector

int hddParseBootDirectory(const char *dir, char *partition, int partitionSize, char *path, int pathSize)
{
    // PSBBN / wLaunchELF can report hdd0:__system:pfs:/launcher or hdd0:/__system/launcher.
    if (strncmp(dir, "hdd0:", 5))
        return -1;
    const char *label = dir + 5;
    if (*label == '/')
        label++;
    size_t n = strcspn(label, ":/\\");
    if (n == 0 || n > APA_IDMAX || n + 5 >= (size_t)partitionSize)
        return -1;
    const char *folder = label + n;
    if (*folder == ':') {
        if (!strncmp(folder, ":pfs:", 5))
            folder += 5;
        else if (!strncmp(folder, ":pfs0:", 6) || !strncmp(folder, ":pfs1:", 6))
            folder += 6;
        else
            return -1;
    }
    if (strchr(folder, ':') || strchr(folder, '\\'))
        return -1;
    int written = snprintf(path, (size_t)pathSize, "%s%s", *folder == '/' ? "" : "/", folder);
    if (written < 0 || written >= pathSize)
        return -1;
    snprintf(partition, (size_t)partitionSize, "hdd0:%.*s", (int)n, label);
    return 0;
}

//-------------------------------------------------------------------------
int hddCheck(void)
{
    int ret;

    ret = fileXioDevctl("hdd0:", HDIOC_STATUS, NULL, 0, NULL, 0);
    LOG("HDD: Status is %d\n", ret);
    // 0 = HDD connected and formatted, 1 = not formatted, 2 = HDD not usable, 3 = HDD not connected.
    if ((ret >= 3) || (ret < 0))
        return -1;

    return ret;
}

//-------------------------------------------------------------------------
// Drive Status (RIPPS2 build 114, akilluminati47): the APA drive's free and total sectors; 0 when no formatted drive
// answers
int hddGetSpace(u32 *totalSectors, u32 *freeSectors)
{
    u32 freeCount = 0;

    if (fileXioDevctl("hdd0:", HDIOC_STATUS, NULL, 0, NULL, 0) != 0)
        return 0;
    // HDIOC_FREESECTOR returns a status and writes the count to its output buffer (RIPPS2 read the status)
    if (fileXioDevctl("hdd0:", HDIOC_FREESECTOR, NULL, 0, &freeCount, sizeof(freeCount)) < 0)
        return 0;
    *totalSectors = (u32)fileXioDevctl("hdd0:", HDIOC_TOTALSECTOR, NULL, 0, NULL, 0);
    *freeSectors = freeCount;
    return *totalSectors > 0;
}

//-------------------------------------------------------------------------
int hddIs48bit(void)
{
    return fileXioDevctl("xhdd0:", ATA_DEVCTL_IS_48BIT, NULL, 0, NULL, 0);
}

//-------------------------------------------------------------------------
int hddSetTransferMode(int type, int mode)
{
    hddAtaSetMode_t *args = (hddAtaSetMode_t *)IOBuffer;

    args->type = type;
    args->mode = mode;

    return fileXioDevctl("xhdd0:", ATA_DEVCTL_SET_TRANSFER_MODE, args, sizeof(hddAtaSetMode_t), NULL, 0);
}

//-------------------------------------------------------------------------
void hddSetIdleTimeout(int timeout)
{
    // From hdparm man:
    // A value of zero means "timeouts  are  disabled":  the
    // device will not automatically enter standby mode.  Values from 1
    // to 240 specify multiples of 5 seconds, yielding timeouts from  5
    // seconds to 20 minutes.  Values from 241 to 251 specify from 1 to
    // 11 units of 30 minutes, yielding timeouts from 30 minutes to 5.5
    // hours.   A  value  of  252  signifies a timeout of 21 minutes. A
    // value of 253 sets a vendor-defined timeout period between 8  and
    // 12  hours, and the value 254 is reserved.  255 is interpreted as
    // 21 minutes plus 15 seconds.  Note that  some  older  drives  may
    // have very different interpretations of these values.

    u8 standbytimer = (u8)timeout;

    fileXioDevctl("hdd0:", HDIOC_IDLE, &standbytimer, 1, NULL, 0);
    fileXioDevctl("hdd1:", HDIOC_IDLE, &standbytimer, 1, NULL, 0);
}

void hddSetIdleImmediate(void)
{
    fileXioDevctl("hdd0:", HDIOC_IDLEIMM, NULL, 0, NULL, 0);
    fileXioDevctl("hdd1:", HDIOC_IDLEIMM, NULL, 0, NULL, 0);
}

// Commit the drive's volatile write cache (ATA FLUSH CACHE). IDLE IMMEDIATE does not promise this,
// and a teardown can end in a power cut before DEV9's own STANDBY IMMEDIATE ever runs.
void hddFlushCache(void)
{
    fileXioDevctl("hdd0:", HDIOC_FLUSH, NULL, 0, NULL, 0);
    fileXioDevctl("hdd1:", HDIOC_FLUSH, NULL, 0, NULL, 0);
}

//-------------------------------------------------------------------------
int hddReadSectors(u32 lba, u32 nsectors, void *buf)
{
    hddAtaTransfer_t *args = (hddAtaTransfer_t *)IOBuffer;

    args->lba = lba;
    args->size = nsectors;

    if (fileXioDevctl("hdd0:", HDIOC_READSECTOR, args, sizeof(hddAtaTransfer_t), buf, nsectors * 512) != 0)
        return -1;

    return 0;
}

//-------------------------------------------------------------------------
struct GameDataEntry
{
    u32 lba, size;
    struct GameDataEntry *next;
    char id[APA_IDMAX + 1];
};

static int hddGetHDLGameInfo(struct GameDataEntry *game, hdl_game_info_t *ginfo)
{
    int ret;

    ret = hddReadSectors(game->lba, 2, IOBuffer);
    if (ret == 0) {

        hdl_apa_header *hdl_header = (hdl_apa_header *)IOBuffer;

        strncpy(ginfo->partition_name, game->id, APA_IDMAX);
        ginfo->partition_name[APA_IDMAX] = '\0';
        strncpy(ginfo->name, hdl_header->gamename, HDL_GAME_NAME_MAX);
        ginfo->name[HDL_GAME_NAME_MAX] = '\0';
        strncpy(ginfo->startup, hdl_header->startup, sizeof(ginfo->startup) - 1);
        ginfo->startup[sizeof(ginfo->startup) - 1] = '\0';
        ginfo->hdl_compat_flags = hdl_header->hdl_compat_flags;
        ginfo->ops2l_compat_flags = hdl_header->ops2l_compat_flags;
        ginfo->dma_type = hdl_header->dma_type;
        ginfo->dma_mode = hdl_header->dma_mode;
        ginfo->layer_break = hdl_header->layer1_start;
        ginfo->disctype = (u8)hdl_header->discType;
        ginfo->start_sector = game->lba;
        ginfo->total_size_in_kb = game->size * 2; // size * 2048 / 1024 = 2x
    } else
        ret = -1;

    return ret;
}

//-------------------------------------------------------------------------
static struct GameDataEntry *GetGameListRecord(struct GameDataEntry *head, const char *partition)
{
    struct GameDataEntry *current;

    for (current = head; current != NULL; current = current->next) {
        if (!strncmp(current->id, partition, APA_IDMAX)) {
            return current;
        }
    }

    return NULL;
}

int hddGetHDLGamelist(hdl_games_list_t *game_list)
{
    struct GameDataEntry *head = NULL, *current = NULL, *next, *pGameEntry;
    unsigned int count = 0, i;
    iox_dirent_t dirent;
    int fd, ret = 0, readResult = 0;

    hddFreeHDLGamelist(game_list);

    fd = fileXioDopen("hdd0:");
    if (fd < 0)
        return fd;

    while ((readResult = fileXioDread(fd, &dirent)) > 0) {
        if (dirent.stat.mode != HDL_FS_MAGIC)
            continue;

        pGameEntry = GetGameListRecord(head, dirent.name);
        if (pGameEntry == NULL) {
            struct GameDataEntry *newEntry = static_cast<GameDataEntry *>(malloc(sizeof(struct GameDataEntry)));
            if (newEntry == NULL) {
                ret = -ENOMEM;
                break;
            }

            if (head == NULL)
                head = newEntry;
            else
                current->next = newEntry;
            current = newEntry;

            strncpy(current->id, dirent.name, APA_IDMAX);
            current->id[APA_IDMAX] = '\0';
            current->next = NULL;
            current->size = 0;
            current->lba = 0;
            count++;
            pGameEntry = current;
        }

        if (!(dirent.stat.attr & APA_FLAG_SUB)) {
            // Note: The APA specification states that there is a 4KB area used for storing the
            // partition's information, before the extended attribute area.
            pGameEntry->lba = dirent.stat.private_5 + (HDL_GAME_DATA_OFFSET + 4096) / 512;
        }

        pGameEntry->size += (dirent.stat.size / 4); // HDD sectors * (512 / 2048) = 0.25x
    }

    fileXioDclose(fd);

    // A directory read error is not "end of APA table". Returning success here used to publish a
    // partial list and made games disappear after a refresh. The caller now builds into a candidate
    // list, so propagating the failure preserves the last-good live array.
    if (ret == 0 && readResult < 0)
        ret = readResult;

    if (ret == 0 && head != NULL) {
        game_list->games = static_cast<hdl_game_info_t *>(malloc(sizeof(hdl_game_info_t) * count));
        if (game_list->games != NULL) {
            memset(game_list->games, 0, sizeof(hdl_game_info_t) * count);

            for (i = 0, current = head; i < count; i++, current = current->next) {
                if ((ret = hddGetHDLGameInfo(current, &game_list->games[i])) != 0)
                    break;
            }

            if (ret != 0) {
                free(game_list->games);
                game_list->games = NULL;
            } else {
                game_list->count = count;
            }
        } else {
            ret = -ENOMEM;
        }
    }

    for (current = head; current != NULL; current = next) {
        next = current->next;
        free(current);
    }

    return ret;
}

//-------------------------------------------------------------------------
void hddFreeHDLGamelist(hdl_games_list_t *game_list)
{
    if (game_list->games != NULL) {
        free(game_list->games);
        game_list->games = NULL;
        game_list->count = 0;
    }
}

//-------------------------------------------------------------------------
static int hddPopsNameCompare(const void *a, const void *b)
{
    return strcmp((const char *)a, (const char *)b);
}

constexpr int HDD_APA_ATTR_MAIN_PARTITION = 0x0000;
constexpr int HDD_APA_FS_TYPE_PFS = 0x0100;

// POPS' pooled HDD layout recognizes exactly eleven container labels: __.POPS and __.POPS0..9.
// A looser prefix match misclassifies labels such as __.POPS12, which POPSLoader treats as a possible
// one-game hidden partition and accepts only after finding IMAGE0.VCD at its root.
static int hddIsPopsContainerName(const char *name)
{
    if (name == NULL || strncmp(name, "__.POPS", 7) != 0)
        return 0;
    return name[7] == '\0' || (name[7] >= '0' && name[7] <= '9' && name[8] == '\0');
}

// __.EMBER / __.EMBER0..9 -- ONE library location, deliberately the same shape as the __.POPS[0-9]?
// containers above, so a user who already knows where their PS1 library lives on an APA drive does
// not have to learn a second convention.
//
// NOT __common. That partition is the OPL DATA home (ART, config) and the place POPSTARTER.ELF is
// loaded FROM by hddResolveHddPopstarter -- it is not where POPS keeps its games, and it is not
// where Ember keeps its games either. An __.EMBER partition is self-contained: its EMBER/ folder
// holds ember.elf, bios.bin and games/, so one mount serves the core and the library both.
static int hddIsEmberContainerName(const char *name)
{
    if (name == NULL || strncmp(name, "__.EMBER", 8) != 0)
        return 0;
    return name[8] == '\0' || (name[8] >= '0' && name[8] <= '9' && name[9] == '\0');
}

int hddIsPopsPartitionGame(const char *name)
{
    if (name == NULL)
        return 0;
    if (strncmp(name, "PP.", 3) != 0 && strncmp(name, "__.", 3) != 0)
        return 0;
    if (name[3] == '\0')
        return 0; // require a non-empty tail after PP. / __.
    return !hddIsPopsContainerName(name);
}

// Candidate test for the POPS walk, named so the shared APA enumerator below can take it as a
// parameter. This includes exact __.POPS / __.POPS0..9 containers and eligible one-game labels.
static int hddIsPopsCandidateName(const char *name)
{
    // __.EMBER[0-9]? has the generic __.<name> shape, but it belongs exclusively to the dedicated
    // Ember pass. Excluding it here keeps the two namespaces disjoint and makes a zero POPS result
    // mean exactly "no POPSTARTER candidates", never "no PS1 content of either core".
    return !hddIsEmberContainerName(name) && (hddIsPopsContainerName(name) || hddIsPopsPartitionGame(name));
}

// PP.<name> / __.<name> one-game installs. Mirror POPSLoader's APA-table filter: only main PFS records
// can be mounted and scanned. In particular, ordinary HDL games also commonly use PP.* labels but have
// mode 0x1337; filtering them here avoids a failed PFS mount for every PS2 game during a VCD refresh.
//
// ONE walk, two callers: the dedupe, the grow-on-demand array, the refusal to publish a partial walk
// and the sort are all the POPS enumerator's own body. Only the name test is passed in.
// Fills up to two lists from ONE walk of the APA table. Every fileXioDread reads a partition header,
// and the headers of a large drive (every HDL game has sub-partitions too) are spread across the
// whole disk, so each walk costs one seek per partition. The PS1 list needs both the POPS and the
// Ember candidates; walking twice doubled that cost. lists[1]/keeps[1] may be NULL for one list.
static int hddCollectPartitionsMulti(hdd_pops_list_t *lists[2], int (*keeps[2])(const char *))
{
    iox_dirent_t dirent;
    int fd, i, k, readResult = 0, ret = 0;
    int counts[2] = {0, 0};
    char(*names[2])[APA_IDMAX + 1] = {NULL, NULL};

    for (k = 0; k < 2; k++) {
        if (lists[k] != NULL) {
            lists[k]->count = 0;
            lists[k]->names = NULL;
        }
    }

    fd = fileXioDopen("hdd0:");
    if (fd < 0)
        return fd; // distinguish an enumeration failure from a valid zero-candidate disk

    while (ret == 0 && (readResult = fileXioDread(fd, &dirent)) > 0) {
        if (dirent.stat.attr != HDD_APA_ATTR_MAIN_PARTITION || dirent.stat.mode != HDD_APA_FS_TYPE_PFS)
            continue; // skip APA sub-partitions and HDL/raw/system formats

        for (k = 0; k < 2; k++) {
            if (lists[k] == NULL || !keeps[k](dirent.name))
                continue; // not a PS1 source of the kind this list collects

            int dup = 0;
            for (i = 0; i < counts[k]; i++) {
                if (!strncmp(names[k][i], dirent.name, APA_IDMAX)) {
                    dup = 1;
                    break;
                }
            }
            if (dup)
                continue;

            char(*grown)[APA_IDMAX + 1] = static_cast<char(*)[APA_IDMAX + 1]>(realloc(names[k], (counts[k] + 1) * sizeof(*names[k])));
            if (grown == NULL) {
                ret = -ENOMEM;
                break;
            }
            names[k] = grown;
            strncpy(names[k][counts[k]], dirent.name, APA_IDMAX);
            names[k][counts[k]][APA_IDMAX] = '\0';
            counts[k]++;
        }
    }
    fileXioDclose(fd);

    if (ret == 0 && readResult < 0)
        ret = readResult;
    if (ret < 0) {
        free(names[0]);
        free(names[1]);
        return ret; // never publish a partial APA partition walk as a complete candidate set
    }

    for (k = 0; k < 2; k++) {
        if (lists[k] == NULL || counts[k] == 0) {
            free(names[k]); // successful enumeration, no candidates of this kind
            continue;
        }
        qsort(names[k], counts[k], sizeof(*names[k]), hddPopsNameCompare);
        lists[k]->names = names[k];
        lists[k]->count = counts[k];
    }
    return counts[0];
}

static int hddCollectPartitions(hdd_pops_list_t *list, int (*keep)(const char *))
{
    hdd_pops_list_t *lists[2] = {list, NULL};
    int (*keeps[2])(const char *) = {keep, NULL};
    return hddCollectPartitionsMulti(lists, keeps);
}

//-------------------------------------------------------------------------
int hddGetPopsPartitionList(hdd_pops_list_t *list)
{
    return hddCollectPartitions(list, hddIsPopsCandidateName);
}

//-------------------------------------------------------------------------
int hddGetEmberPartitionList(hdd_pops_list_t *list)
{
    return hddCollectPartitions(list, hddIsEmberContainerName);
}

//-------------------------------------------------------------------------
int hddGetPs1PartitionLists(hdd_pops_list_t *pops, hdd_pops_list_t *ember)
{
    hdd_pops_list_t *lists[2] = {pops, ember};
    int (*keeps[2])(const char *) = {hddIsPopsCandidateName, hddIsEmberContainerName};
    return hddCollectPartitionsMulti(lists, keeps);
}

//-------------------------------------------------------------------------
void hddFreePopsPartitionList(hdd_pops_list_t *list)
{
    if (list != NULL) {
        free(list->names);
        list->names = NULL;
        list->count = 0;
    }
}

//-------------------------------------------------------------------------
int hddGetPartitionInfo(const char *name, apa_sub_t *parts)
{
    u32 lba;
    iox_stat_t stat;
    apa_header_t *header;
    int result, i;

    if ((result = fileXioGetStat(name, &stat)) >= 0) {
        lba = stat.private_5;
        header = (apa_header_t *)IOBuffer;

        if (hddReadSectors(lba, sizeof(apa_header_t) / 512, header) == 0) {
            parts[0].start = header->start;
            parts[0].length = header->length;

            // Clamp the on-disk sub-partition count to the caller's parts[APA_MAXSUB+1]
            // array; a corrupt or foreign APA header could otherwise overflow it.
            int nsub = header->nsub;
            if (nsub > APA_MAXSUB)
                nsub = APA_MAXSUB;

            for (i = 0; i < nsub; i++)
                parts[1 + i] = header->subs[i];

            result = nsub + 1;
        } else
            result = -EIO;
    }

    return result;
}

//-------------------------------------------------------------------------
int hddGetFileBlockInfo(const char *name, const apa_sub_t *subs, pfs_blockinfo_t *blocks, int max)
{
    u32 lba;
    iox_stat_t stat;
    pfs_inode_t *inode;
    int result;

    if ((result = fileXioGetStat(name, &stat)) >= 0) {
        lba = subs[stat.private_4].start + stat.private_5;
        inode = (pfs_inode_t *)IOBuffer;

        if (hddReadSectors(lba, sizeof(pfs_inode_t) / 512, inode) == 0) {
            const u32 *word = (const u32 *)inode;
            u32 sum = 0;
            for (unsigned int w = 1; w < sizeof(pfs_inode_t) / sizeof(u32); w++)
                sum += word[w];

            // This reads the disk, not PFS's cache: anything but a committed inode -- the magic and
            // checksum PFS itself demands before it trusts one -- is a map nobody may write through.
            if (inode->magic != PFS_SEGD_MAGIC || inode->checksum != sum) {
                diagLog("HDD VMC map: LBA %u (part %u + %u) magic %08X checksum %08X sum %08X", (unsigned)lba,
                        (unsigned)stat.private_4, (unsigned)stat.private_5, (unsigned)inode->magic, (unsigned)inode->checksum, (unsigned)sum);
                result = -EIO;
            } else if (inode->number_data < (u32)max) {
                memcpy(blocks, inode->data, inode->number_data * sizeof(pfs_blockinfo_t));
                result = inode->number_data;
            } else
                result = -ENOMEM;
        } else {
            diagLog("HDD VMC map: LBA %u (part %u + %u) could not be read", (unsigned)lba, (unsigned)stat.private_4, (unsigned)stat.private_5);
            result = -EIO;
        }
    } else
        diagLog("HDD VMC map: getstat %d", result);

    return result;
}
