/*
  Drive Status, ported from RIPPS2 build 114 (akilluminati47/RIPPS2, ripps2status.c: DRIVES and SAVE DIAGNOSTICS).

  Every drive RiptOPL sees, with the space it says it has: each started BDM drive by its driver (format, free space,
  cluster size), the APA HDD, MMCE cards and memory cards, then where the settings live. The other sections show
  hardware and loader defaults. Save Diagnostics writes the whole snapshot and recent log to DIAG.TXT.
*/

#define NEWLIB_PORT_AWARE // fileXioDopen and fileXioDevctl: the driver name and the devctls have no POSIX call

#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <dirent.h>
#include <libmc.h>
#include <fileXio_rpc.h>

#include "include/opl.h"
#include "include/riptlite.h"
#include "include/gui.h"
#include "include/guiint.h"
#include "include/lang.h"
#include "include/dialogs.h"
#include "include/config.h"
#include "include/sound.h"
#include "include/bdmsupport.h"
#include "include/hddsupport.h"
#include "include/iosupport.h"
#include "include/diaglog.h"
#include "include/drivestatus.h"
#include "include/mmcesupport.h"
#include "include/pad.h"
#include "modules/vmc/genvmc/vmc_alloc.h" // BDM_DEVCTL_VOLINFO, shared with the driver

#define DS_LINE_SIZE         160
#define DS_SUMMARY_LINES     8
#define DS_SUMMARY_LINE_SIZE 288

enum {
    DS_DEVICES,
    DS_HARDWARE,
    DS_NEUTRINO,
    DS_EMBER,
    DS_SECTION_COUNT
};

static char dsLines[DSTAT_LINES][DS_LINE_SIZE];
static int dsCount;
// Devices needs more rows and wider lines than the short hardware and loader summaries.
static char dsSummary[DS_SECTION_COUNT - 1][DS_SUMMARY_LINES][DS_SUMMARY_LINE_SIZE];
static int dsSection;

static const char *const dsReportTitles[] = {"Devices", "Hardware", "Neutrino defaults", "Ember defaults"};

// "12.3 GB" from KB
void dsSizeText(unsigned long long kb, char *out, int size)
{
    if (kb >= 1024ULL * 1024 * 1024)
        snprintf(out, size, "%u.%u TB", (unsigned)(kb >> 30), (unsigned)((kb & ((1ULL << 30) - 1)) * 10 >> 30));
    else if (kb >= 1024 * 1024)
        snprintf(out, size, "%u.%u GB", (unsigned)(kb >> 20), (unsigned)((kb & ((1 << 20) - 1)) * 10 >> 20));
    else if (kb >= 1024)
        snprintf(out, size, "%u MB", (unsigned)(kb >> 10));
    else
        snprintf(out, size, "%u KB", (unsigned)kb);
}

// A BDM driver by what it is; NULL for the exFAT HDD, which the caller names in the chosen language
const char *dsDriverLabel(const char *driver)
{
    if (!strcmp(driver, "usb"))
        return "USB";
    if (!strcmp(driver, "sd") || !strcmp(driver, "ilink"))
        return "iLink";
    if (!strcmp(driver, "sdc") || !strcmp(driver, "mx4sio"))
        return "MX4SIO";
    if (!strcmp(driver, "udp"))
        return "UDPBD";
    if (!strcmp(driver, "ata"))
        return NULL;
    return driver;
}

const char *dsFsName(unsigned int fsType)
{
    return fsType == 4 ? "exFAT" : fsType == 3 ? "FAT32" :
                               fsType == 2     ? "FAT16" :
                                                 "FAT12";
}

static char *dsAdd(void)
{
    if (dsCount >= DSTAT_LINES)
        return NULL;
    return dsLines[dsCount++];
}

static void dsScan(void)
{
    char *line, root[16], driver[32], a[24], b[24], c[24];
    unsigned int o[4];
    int i;

    dsCount = 0;

    for (i = 0; i < MAX_BDM_DEVICES; i++) {
        const char *label;
        int n, dir;
        snprintf(root, sizeof(root), "mass%d:/", i);
        driver[0] = '\0';
        if ((dir = fileXioDopen(root)) < 0)
            continue; // nothing mounted in this slot
        bdmReadDriverName(dir, driver, sizeof(driver));
        fileXioDclose(dir);
        if ((line = dsAdd()) == NULL)
            break;
        label = driver[0] ? dsDriverLabel(driver) : _l(_STR_DRIVE_STATUS_UNKNOWN);
        n = snprintf(line, DS_LINE_SIZE, "mass%d:/  %s", i, label != NULL ? label : _l(_STR_DRIVE_STATUS_EXFAT_HDD));
        root[strlen(root) - 1] = '\0'; // the devctl goes to "massN:"
        memset(o, 0, sizeof(o));
        if (n < DS_LINE_SIZE && fileXioDevctl(root, BDM_DEVCTL_VOLINFO, NULL, 0, o, sizeof(o)) == 0 && o[2] != 0 && o[3] >= 1 && o[3] <= 4) {
            dsSizeText((unsigned long long)o[0] * o[2] / 1024, a, sizeof(a)); // o[0], o[1]: clusters; o[2]: cluster bytes
            dsSizeText((unsigned long long)o[1] * o[2] / 1024, b, sizeof(b));
            char space[DS_LINE_SIZE];
            if (o[2] >= 1024)
                dsSizeText(o[2] / 1024, c, sizeof(c));
            else
                snprintf(c, sizeof(c), "%u B", o[2]);
            snprintf(space, sizeof(space), _l(_STR_DRIVE_STATUS_SPACE), a, b, dsFsName(o[3]), c);
            snprintf(line + n, DS_LINE_SIZE - n, "   %s", space);
        }
    }

#if !defined(RIPTOPLITE_MODULAR) || LITE_HAS_APA
    {
        u32 total = 0, freeS = 0;
        if (hddModulesAreLoaded() && hddGetSpace(&total, &freeS) && (line = dsAdd()) != NULL) {
            dsSizeText(freeS / 2, a, sizeof(a));
            dsSizeText(total / 2, b, sizeof(b));
            snprintf(line, DS_LINE_SIZE, _l(_STR_DRIVE_STATUS_HDD), a, b);
        }
    }
#endif

#if LITE_HAS_MMCE_TOOLS
    for (i = 0; i < 2; i++) {
        DIR *d;
        snprintf(root, sizeof(root), "mmce%d:/", i);
        if ((d = opendir(root)) == NULL)
            continue;
        closedir(d);
        if ((line = dsAdd()) != NULL)
            snprintf(line, DS_LINE_SIZE, "%s  MMCE", root);
    }
#endif

    for (i = 0; i < 2; i++) {
        int type = 0, freeClusters = -1, format = 0, result = -1;
        mcGetInfo(i, 0, &type, &freeClusters, &format);
        mcSync(0, NULL, &result); // mcGetInfo is async; the values are good after the sync
        if (type != sceMcTypePS2 || format != MC_FORMATTED || freeClusters < 0 || (line = dsAdd()) == NULL)
            continue;
        snprintf(line, DS_LINE_SIZE, _l(_STR_DRIVE_STATUS_MC), i + 1, freeClusters); // a card's cluster is 1 KB
    }

    if (dsCount == 0 && (line = dsAdd()) != NULL)
        snprintf(line, DS_LINE_SIZE, "%s", _l(_STR_DRIVE_STATUS_NONE));
    if ((line = dsAdd()) != NULL)
        snprintf(line, DS_LINE_SIZE, _l(_STR_DRIVE_STATUS_SETTINGS), configGetHomePath());
}

// Keep the menu responsive while a drive starts or reports its storage information.
static void (*dsScanJob)(void);
static volatile int dsScanBusy, dsScanDone;

static void dsScanWorker(void)
{
    dsScanJob();
    dsScanDone = 1;
    dsScanBusy = 0;
}

void dsRunScan(void (*scan)(void))
{
    const char *message = _l(_STR_DRIVE_STATUS_SCANNING);

    dsScanJob = scan;
    dsScanDone = 0;
    dsScanBusy = 1;
    guiWaitSecondsBegin(message);
    guiHandleDeferedIO(&dsScanBusy, message, IO_CUSTOM_SIMPLEACTION, reinterpret_cast<void *>(&dsScanWorker), 0, &guiWaitSecondsStatus);
    if (!dsScanDone) { // the request could not be queued: scan here, as before
        guiRenderTextScreen(message);
        scan();
    }
}

static void dsSet(int section, int line, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    vsnprintf(dsSummary[section - 1][line], DS_SUMMARY_LINE_SIZE, format, args);
    va_end(args);
}

template <size_t Count>
static const char *dsOption(const char *const (&options)[Count], int value)
{
    return (unsigned)value < Count ? options[value] : "Unknown";
}

static const char *dsOnOff(int enabled)
{
    return enabled ? "On" : "Off";
}

static void dsCaptureSummary(void)
{
    const char *const startModes[] = {"Off", "Manual", "Auto"};
    const char *const protocols[] = {"Off", "SMB", "UDPFS (files)", "UDPFS (image)", "UDPBD", "HTTP", "NFS"};
    const char *const neutrinoVideo[] = {"Off", "240p", "480p", "1080i x1", "1080i x2", "1080i x3"};
    const char *const neutrinoGsm[] = {"Off", "Type 1 (GSM/OPL)", "Type 2", "Type 3"};
    const char *const emberDisplay[] = {"Ember default", "240p", "480i", "480p"};
    const char *const emberTiming[] = {"Ember default", "Auto", "NTSC", "PAL"};
    const char *const emberDither[] = {"Ember default", "On", "Off"};
    const char *const emberShading[] = {"Ember default", "15-bit", "24-bit"};
    const char *const emberController[] = {"Ember default", "Auto", "Analog", "D2A"};
    char romver[15] = {0};
    u32 missed = 0, empty = 0;
    int fd = open("rom0:ROMVER", O_RDONLY);

    if (fd >= 0) {
        if (read(fd, romver, sizeof(romver) - 1) != sizeof(romver) - 1 ||
            strspn(romver, "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ") != sizeof(romver) - 1)
            romver[0] = '\0';
        close(fd);
    }
    padGetFaultCounters(&missed, &empty);
    dsSet(DS_HARDWARE, 0, "Build: %s", OPL_VERSION);
    dsSet(DS_HARDWARE, 1, "ROM version: %s", romver[0] ? romver : "Unavailable");
    dsSet(DS_HARDWARE, 2, "Pad reads, longest streak: %u missed, %u empty", (unsigned)missed, (unsigned)empty);
    dsSet(DS_HARDWARE, 3, "MMCE Game ID: %s", mmceGameIdModeLabel(gMMCEEnableGameID));
    dsSet(DS_HARDWARE, 4, "Start: BDM %s, APA HDD %s, MMCE %s",
          dsOption(startModes, gBDMStartMode), dsOption(startModes, gHDDStartMode), dsOption(startModes, gMMCEStartMode));
    dsSet(DS_HARDWARE, 5, "BDM: USB %s, i.LINK %s, MX4SIO %s, PC Card %s",
          dsOnOff(gEnableUSB), dsOnOff(gEnableILK), dsOnOff(gEnableMX4SIO), dsOnOff(gEnablePCCF));
    dsSet(DS_HARDWARE, 6, "exFAT HDD %s, DVR %s, Network: %s (%s)",
          dsOnOff(gEnableBdmHDD), dsOnOff(gEnableDVR), dsOption(protocols, gNetworkProtocol), dsOption(startModes, gNetStartMode));
    // Shown because "no boot logo" reports start here: with this Off no core is asked for the logo.
    dsSet(DS_HARDWARE, 7, "PS2 logo: %s", dsOnOff(gPS2Logo));

    dsSet(DS_NEUTRINO, 0, "Default PS2 core: %s", gDefaultCoreLoader == 1 ? "Neutrino" : "OPL");
    dsSet(DS_NEUTRINO, 1, "ELF location: %s", gNeutrinoPath[0] ? "Custom path configured" : "Auto (game device, then memory card)");
    dsSet(DS_NEUTRINO, 2, "Video: %s", dsOption(neutrinoVideo, gNeutrinoVideoDefault));
    dsSet(DS_NEUTRINO, 3, "GSM compatibility: %s", gNeutrinoVideoDefault ? dsOption(neutrinoGsm, gNeutrinoGsmCompDefault) : "Inactive");
    dsSet(DS_NEUTRINO, 4, "Auto -elf argument: %s", dsOnOff(gNeutrinoElfArg));
    dsSet(DS_NEUTRINO, 5, "Show launch arguments: %s", dsOnOff(gNeutrinoShowArgs));
    dsSet(DS_NEUTRINO, 6, "Extra launch arguments: %s", gNeutrinoArgs[0] ? "Configured" : "None");

    // Unset and explicitly Default both pass the choice through to Ember.
    dsSet(DS_EMBER, 0, "Display: %s", dsOption(emberDisplay, gEmberDisplay == EMBER_SETTING_UNSET ? 0 : gEmberDisplay));
    dsSet(DS_EMBER, 1, "Timing: %s", dsOption(emberTiming, gEmberTiming == EMBER_SETTING_UNSET ? 0 : gEmberTiming));
    dsSet(DS_EMBER, 2, "Dither: %s", dsOption(emberDither, gEmberDither == EMBER_SETTING_UNSET ? 0 : gEmberDither));
    dsSet(DS_EMBER, 3, "Shading: %s", dsOption(emberShading, gEmberShading == EMBER_SETTING_UNSET ? 0 : gEmberShading));
    dsSet(DS_EMBER, 4, "Controller: %s", dsOption(emberController, gEmberController == EMBER_SETTING_UNSET ? 0 : gEmberController));
    // Report the configured path, not the resolved ELF: a missing custom file falls back to the game device, then MC.
    dsSet(DS_EMBER, 5, "POPSTARTER configured path: %s", gPopstarterPath[0] ? gPopstarterPath : "None (automatic)");
    dsSet(DS_EMBER, 6, "POPSTARTER fallback: game device, then memory card");
}

static const char *dsRow(int section, int index)
{
    if (section == DS_DEVICES)
        return index < dsCount ? dsLines[index] : "";
    return index < DS_SUMMARY_LINES ? dsSummary[section - 1][index] : "";
}

static void dsShowSection(int section)
{
    dsSection = section;
    for (int i = 0; i < DSTAT_LINES; i++) {
        const char *row = dsRow(section, i);
        diaSetLabel(diaDriveStatus, DSTAT_LINE_FIRST + i, row);
        diaSetVisible(diaDriveStatus, DSTAT_LINE_FIRST + i, row[0] != '\0');
    }
}

static int dsUpdateSection(int modified)
{
    if (modified) {
        int section = dsSection;
        diaGetInt(diaDriveStatus, DSTAT_SECTION, &section);
        if (section != dsSection)
            dsShowSection(section);
    }
    return 0;
}

static int dsWriteBuf(int fd, const char *buf, int len)
{
    int off = 0;
    if (len <= 0)
        return 1;
    while (off < len) {
        int w = write(fd, buf + off, len - off);
        if (w <= 0)
            return 0;
        off += w;
    }
    return 1;
}

static int dsAppendLine(int fd, char *out, int outSize, int *used, const char *line)
{
    char buf[DS_SUMMARY_LINE_SIZE + 4];
    int len = snprintf(buf, sizeof(buf), "%s\r\n", line);
    if (len <= 0 || len >= (int)sizeof(buf) || len > outSize)
        return 0;
    if (*used + len > outSize) {
        if (!dsWriteBuf(fd, out, *used))
            return 0;
        *used = 0;
    }
    memcpy(out + *used, buf, len);
    *used += len;
    return 1;
}

static int dsWriteSummary(int fd)
{
    char out[4096];
    int used = 0;

    for (int section = 0; section < DS_SECTION_COUNT; section++) {
        if (!dsAppendLine(fd, out, sizeof(out), &used, dsReportTitles[section]))
            return 0;
        for (int i = 0; i < DSTAT_LINES; i++) {
            const char *row = dsRow(section, i);
            if (row[0] && !dsAppendLine(fd, out, sizeof(out), &used, row))
                return 0;
        }
        if (!dsAppendLine(fd, out, sizeof(out), &used, ""))
            return 0;
    }
    return dsAppendLine(fd, out, sizeof(out), &used, "Recent log") && dsWriteBuf(fd, out, used);
}

void guiShowDriveStatus(void)
{
    const unsigned int sectionIds[] = {_STR_DIAGNOSTICS_DEVICES, _STR_DIAGNOSTICS_HARDWARE, _STR_NEUTRINO_DEFAULTS, _STR_DIAGNOSTICS_EMBER};
    const char *sections[DS_SECTION_COUNT + 1] = {};

    // The IO thread may replace the language table while this dialog is open.
    guiLock();
    for (int i = 0; i < DS_SECTION_COUNT; i++)
        sections[i] = _l(sectionIds[i]);
    const char **snapshot = guiCopyNameList(sections);
    guiUnlock();

    if (snapshot == NULL) {
        for (int i = 0; i < DS_SECTION_COUNT; i++)
            sections[i] = internalEnglish[sectionIds[i]];
    }
    diaSetEnum(diaDriveStatus, DSTAT_SECTION, snapshot != NULL ? snapshot : sections);
    diaSetInt(diaDriveStatus, DSTAT_SECTION, DS_DEVICES);
    dsRunScan(&dsScan);
    dsCaptureSummary();
    diagLog("drive status: %d lines", dsCount);
    dsShowSection(DS_DEVICES);
    while (diaExecuteDialog(diaDriveStatus, DSTAT_SECTION, 1, dsUpdateSection) == DSTAT_SAVE_DIAG) {
        char where[300], msg[400];
        int ok = diagSaveReport(NULL, where, sizeof(where), dsWriteSummary);
        snprintf(msg, sizeof(msg), _l(ok ? _STR_DIAG_SAVED : _STR_DIAG_SAVE_FAILED), where);
        if (!ok) {
            const char *stage = NULL;
            int err = diagLastSaveError(&stage);
            if (stage != NULL && err != 0) {
                size_t used = strlen(msg);
                snprintf(msg + used, sizeof(msg) - used, " (%s: errno %d)", stage, err);
            }
        }
        guiMsgBox(msg, 0, NULL);
    }
    diaSetEnum(diaDriveStatus, DSTAT_SECTION, NULL);
    guiFreeNameList(snapshot);
}
