// RiptOPLite's device mask (include/riptlite.h). A full build compiles this to three empty functions.
#include "include/riptlite.h"
#include "include/opl.h"
#include "include/iosupport.h"
#include "include/config.h"

#include <string.h>

int gLiteStartMode = START_MODE_DISABLED;

#ifdef RIPTOPLITE

namespace
{

// The keys whose value this build forces. The file keeps the full build's values for them: they are
// read here when the file is read and written back over whatever the lite build set before it is
// saved, so running a lite build never changes which sources the full one uses.
const char *const kDeviceKeys[] = {
#if LITE_SINGLE_DEVICE
    CONFIG_OPL_DEFAULT_DEVICE,
    CONFIG_OPL_BDM_MODE,
    CONFIG_OPL_HDD_MODE,
    CONFIG_OPL_ETH_MODE,
    CONFIG_OPL_MMCE_MODE,
    CONFIG_OPL_ENABLE_USB,
    CONFIG_OPL_ENABLE_ILINK,
    CONFIG_OPL_ENABLE_MX4SIO,
    CONFIG_OPL_ENABLE_PCCF,
#if !LITE_HAS_DVR
    CONFIG_OPL_ENABLE_DVR, // the HDD build keeps the user's own choice
#endif
    CONFIG_OPL_ENABLE_BDMHDD,
    CONFIG_OPL_ENABLE_UDPBD,
    CONFIG_OPL_NETWORK_PROTOCOL,
    CONFIG_OPL_NET_START_MODE,
    CONFIG_OPL_NET_PROTOCOL_PICK,
    CONFIG_OPL_NET_BOOT_PROTOCOL,
#else
#if !LITE_HAS_APA
    CONFIG_OPL_HDD_MODE,
    CONFIG_OPL_ENABLE_BDMHDD,
#endif
#if !LITE_HAS_MMCE_GAMES
    CONFIG_OPL_MMCE_MODE,
    CONFIG_OPL_MMCEIGR_SLOT,
    CONFIG_OPL_MMCE_GAMEID,
#endif
#if !LITE_HAS_ILINK
    CONFIG_OPL_ENABLE_ILINK,
#endif
#if !LITE_HAS_MX4SIO
    CONFIG_OPL_ENABLE_MX4SIO,
#endif
#if !LITE_HAS_PCCF
    CONFIG_OPL_ENABLE_PCCF,
#endif
#if !LITE_HAS_DVR
    CONFIG_OPL_ENABLE_DVR,
#endif
#if !LITE_HAS_TCPIP
    CONFIG_OPL_ETH_MODE,
    CONFIG_OPL_ENABLE_UDPBD,
    CONFIG_OPL_SMB_DIALECT,
    CONFIG_OPL_UDPFS_ACCESS,
    CONFIG_OPL_NETWORK_PROTOCOL,
    CONFIG_OPL_NET_START_MODE,
    CONFIG_OPL_NET_PROTOCOL_PICK,
    CONFIG_OPL_NET_BOOT_PROTOCOL,
#endif
#endif
    nullptr,
};
constexpr unsigned kDeviceKeyCount = sizeof(kDeviceKeys) / sizeof(kDeviceKeys[0]);

// The file's text for each key; present[i] == 0 when the file did not have it.
char gRemembered[kDeviceKeyCount][16];
unsigned char gPresent[kDeviceKeyCount];

#ifdef RIPTOPLITE_MODULAR
int gOmittedDefaultDevice = -1;

bool omittedDefaultDevice(int mode)
{
    return (!LITE_HAS_APA && mode == HDD_MODE) ||
           (!LITE_HAS_MMCE_GAMES && isMmceMode(mode)) ||
           (!LITE_HAS_NET_SOURCE && (mode == ETH_MODE || mode == UDPFS_MODE || mode == HTTP_MODE));
}
#endif

} // namespace

void liteApplyDeviceMask(void)
{
#if LITE_SINGLE_DEVICE
    gEnableUSB = LITE_HAS_USB;
    gEnableMX4SIO = LITE_HAS_MX4SIO;
    gEnableILK = LITE_HAS_ILINK;
    gEnableBdmHDD = LITE_HAS_BDMHDD;
    gEnablePCCF = 0;
#if !LITE_HAS_DVR
    gEnableDVR = 0;
#endif

    // The one source starts only as the user set it (Game Sources > Start Mode). Off by default:
    // the user turns on what they want.
    if (gLiteStartMode < START_MODE_DISABLED || gLiteStartMode > START_MODE_AUTO)
        gLiteStartMode = START_MODE_DISABLED;
#if LITE_HAS_BDM
    gBDMStartMode = gLiteStartMode;
#else
    gBDMStartMode = START_MODE_DISABLED;
#endif
    gHDDStartMode = LITE_HAS_APA ? gLiteStartMode : START_MODE_DISABLED;
    gMMCEStartMode = LITE_HAS_MMCE_GAMES ? gLiteStartMode : START_MODE_DISABLED;

    // The network: this build's protocol, or none.
#if LITE_HAS_SMB
    gNetworkProtocol = NET_PROTO_SMB;
#elif LITE_HAS_UDPBD
    gNetworkProtocol = NET_PROTO_UDPBD;
#elif LITE_HAS_UDPFS
    gNetworkProtocol = gUdpfsAccessMode ? NET_PROTO_UDPFSBD : NET_PROTO_UDPFS;
#else
    gNetworkProtocol = NET_PROTO_OFF;
#endif
    if (gNetworkProtocol == NET_PROTO_OFF) {
        gNetStartMode = START_MODE_DISABLED;
        gNetProtocolPick = NET_PROTO_SMB; // the shipped default: never a protocol this build lacks
    } else {
        gNetProtocolPick = gNetworkProtocol; // remembered, so turning the source on picks it
        gNetStartMode = gLiteStartMode;
        if (gNetStartMode == START_MODE_DISABLED)
            gNetworkProtocol = NET_PROTO_OFF; // Off means Off, as in the full build's reconcile
    }
    // The legacy shadows, derived as settingsio.cpp derives them.
    gEnableUDPBD = (gNetworkProtocol == NET_PROTO_UDPBD || gNetworkProtocol == NET_PROTO_UDPFSBD);
    gNetBootProtocol = (gNetworkProtocol == NET_PROTO_UDPFSBD) ? NET_BOOT_UDPFS : NET_BOOT_UDPBD;
    gETHStartMode = (gNetworkProtocol == NET_PROTO_SMB) ? gNetStartMode : START_MODE_DISABLED;

    // Open on this build's page. Apps and Favourites stay a valid choice. A network page is
    // reached through ETH_MODE whatever the protocol (opl.cpp deferredInit).
    if (gDefaultDevice != APP_MODE && gDefaultDevice != FAV_MODE) {
#if LITE_HAS_APA
        gDefaultDevice = HDD_MODE;
#elif LITE_HAS_MMCE_GAMES
        gDefaultDevice = MMCE_MODE;
#elif LITE_HAS_NET_SOURCE
        gDefaultDevice = ETH_MODE;
#else
        gDefaultDevice = BDM_MODE;
#endif
    }
#else
    if (!LITE_HAS_APA) {
        gHDDStartMode = START_MODE_DISABLED;
        gEnableBdmHDD = 0;
    }
    if (!LITE_HAS_MMCE_TOOLS) {
        gMMCEStartMode = START_MODE_DISABLED;
        gMMCEIGRSlot = 0;
        gMMCEEnableGameID = 0;
    }
    if (!LITE_HAS_MX4SIO)
        gEnableMX4SIO = 0;
    if (!LITE_HAS_ILINK)
        gEnableILK = 0;
    if (!LITE_HAS_PCCF)
        gEnablePCCF = 0;
    if (!LITE_HAS_DVR)
        gEnableDVR = 0;
    if (!LITE_HAS_TCPIP) {
        gNetStartMode = gETHStartMode = START_MODE_DISABLED;
        gNetworkProtocol = NET_PROTO_OFF;
        gEnableUDPBD = 0;
    }
    if (omittedDefaultDevice(gDefaultDevice))
        gDefaultDevice = BDM_MODE;
#endif
}

void liteRememberDeviceKeys(config_set_t *configOPL)
{
#ifdef RIPTOPLITE_MODULAR
    int defaultDevice;
    gOmittedDefaultDevice = -1;
    if (configOPL && configGetInt(configOPL, CONFIG_OPL_DEFAULT_DEVICE, &defaultDevice) &&
        omittedDefaultDevice(defaultDevice))
        gOmittedDefaultDevice = defaultDevice;
#endif
    for (unsigned i = 0; kDeviceKeys[i]; i++) {
        const char *value = NULL;
        gPresent[i] = configOPL != NULL && configGetStr(configOPL, kDeviceKeys[i], &value) && value != NULL &&
                      strlen(value) < sizeof(gRemembered[i]);
        if (gPresent[i])
            strcpy(gRemembered[i], value);
    }
}

void liteRestoreDeviceKeys(config_set_t *configOPL)
{
    if (configOPL == NULL)
        return;
#ifdef RIPTOPLITE_MODULAR
    if (gDefaultDevice != BDM_MODE)
        gOmittedDefaultDevice = -1; // A saved choice supersedes the default hidden by this build.
    else if (gOmittedDefaultDevice >= 0)
        configSetInt(configOPL, CONFIG_OPL_DEFAULT_DEVICE, gOmittedDefaultDevice);
#endif
    for (unsigned i = 0; kDeviceKeys[i]; i++) {
        if (gPresent[i])
            configSetStr(configOPL, kDeviceKeys[i], gRemembered[i]);
        else
            configRemoveKey(configOPL, kDeviceKeys[i]);
    }
}

#else // full build

void liteApplyDeviceMask(void)
{
}

void liteRememberDeviceKeys(config_set_t *)
{
}

void liteRestoreDeviceKeys(config_set_t *)
{
}

#endif
