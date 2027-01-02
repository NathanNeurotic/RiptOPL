#!/usr/bin/env python3
"""Host checks for menu-side USB Tethering (RNDIS) integration."""
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[2]
failed = []


def read(rel):
    return (ROOT / rel).read_text(encoding="utf-8", errors="replace").replace("\r\n", "\n")


def check(cond, msg):
    if not cond:
        failed.append(msg)
        print("FAIL:", msg)


# 1. ps2.yaml & lite_devices.py classification
ps2_yaml = read("ps2.yaml")
check("- name: usbrndis\n" in ps2_yaml, "ps2.yaml missing usbrndis target")
check("usbrndis" in ps2_yaml.split("embed_irx:")[1], "riptopl embed_irx missing usbrndis")

sys.path.insert(0, str(ROOT / "tools"))
import lite_devices  # noqa: E402

check("usbrndis" in lite_devices.ALWAYS, "usbrndis missing from lite_devices.ALWAYS")
check("usbrndis" in lite_devices.NETWORK, "usbrndis missing from lite_devices.NETWORK")
check(not (lite_devices.DEVICE_SPECIFIC & lite_devices.ALWAYS), "DEVICE_SPECIFIC and ALWAYS overlap")

# 2. NetSupport USB RNDIS guards (MAC latching, NetManSetLinkMode skip, DEV9 skip)
netsup = read("src/sources/netsupport.cpp")
check("loadedAdapter_ == NET_ADAPTER_USB_RNDIS" in netsup, "netsupport.cpp missing USB RNDIS adapter branch")
check("NetManSetMainIF(\"URN\")" in netsup, "netsupport.cpp does not select URN as main NetMan IF")
check("if (loadedAdapter_ == NET_ADAPTER_USB_RNDIS)\n        return 0;" in netsup,
      "applyNetifConfig must skip NetManSetLinkMode for USB RNDIS")
check("dev9Claimed_ = false;" in netsup, "netsupport.cpp must skip DEV9 claim for USB RNDIS")
check("if (!tcpipReady_ && !startTcpip())" in netsup,
      "initApplyConfig must defer ps2ip-nm load until USB RNDIS link-up")

# 3. DEV9 shutdown refcount guards
for rel in ("src/sources/ethsupport.cpp", "src/sources/httpsupport.cpp", "src/sources/clocksync.cpp"):
    check("netClaimedDev9()" in read(rel), f"{rel} must gate sysShutdownDev9 on netClaimedDev9()")

# 4. conf_network.cfg persistence
check('#define CONFIG_NET_ADAPTER            "net_adapter"' in read("include/config.h"),
      "include/config.h missing CONFIG_NET_ADAPTER")
settingsio = read("src/app/settingsio.cpp")
check("CONFIG_NET_ADAPTER" in settingsio, "settingsio.cpp missing CONFIG_NET_ADAPTER persistence")

# 5. usbd-ra descriptor bounds + multi-configuration fallback + bounded find_rndis scan + settings tab
hcd = read("modules/usb/usbd-ra/src/hcd.c")
check("if ((type == 0) || (descBuf->bDescriptorType == type))" in hcd,
      "hcd.c doGetDeviceStaticDescriptor must bound-check type == 0 inside the while loop")
hub = read("modules/usb/usbd-ra/src/hub.c")
check("if (curDescNum > 0) {" in hub and "connectNewDevice(dev);" in hub,
      "hub.c fetchConfigDescriptors must connect devices when later configurations overflow static desc buffer")
rndis_core = read("modules/network/usbrndis/rndis_core.c")
check("sceUsbdScanStaticDescriptor(devId, cfg, USB_DT_CONFIG)" in rndis_core,
      "rndis_core.c find_rndis must iterate configurations via USB_DT_CONFIG")
settingsnav = read("src/ui/settingsnav.cpp")
check("NETCFG_ADAPTER" in settingsnav, "settingsnav.cpp must place NETCFG_ADAPTER in a Network Settings tab")

# 6. NetMan driver must never return 0 for SET_LINK_MODE (NetManSetLinkMode waits for EVF_DOWN forever)
netman_drv = read("modules/network/usbrndis/usbrndis_netman.c")
check("NETMAN_NETIF_IOCTL_ETH_SET_LINK_MODE" not in netman_drv,
      "usbrndis_netman.c must not handle SET_LINK_MODE")
check('"URN"' in netman_drv, "usbrndis_netman.c missing URN interface name")

# 7. Stage 2 (in-game HTTP / SMB / NFS streaming over USB RNDIS)
check("- name: usbrndis_ingame\n" in ps2_yaml, "ps2.yaml missing usbrndis_ingame target")
check("usbrndis_ingame" in ps2_yaml.split("embed_irx:")[1], "riptopl embed_irx missing usbrndis_ingame")
check("usbrndis_ingame" in lite_devices.DEVICES["smb"]["keep"], "usbrndis_ingame missing from lite_devices SMB keep")
check("usbrndis_ingame" in lite_devices.RA_ALWAYS, "usbrndis_ingame missing from lite_devices.RA_ALWAYS")
check("usbrndis_ingame" in lite_devices.NETWORK, "usbrndis_ingame missing from lite_devices.NETWORK")

cdvd_cfg = read("modules/iopcore/common/cdvd_config.h")
check("#define IOPCORE_SKIP_DEV9" in cdvd_cfg, "cdvd_config.h missing IOPCORE_SKIP_DEV9")
cdvdman = read("modules/iopcore/cdvdman/cdvdman.c")
check("if (!(cdvdman_settings.common.flags & IOPCORE_SKIP_DEV9))" in cdvdman,
      "cdvdman.c must guard dev9d_init() with IOPCORE_SKIP_DEV9")

corecfg = read("ee_core/include/coreconfig.h")
check("unsigned char UsbNet;" in corecfg, "coreconfig.h missing UsbNet field")

system = read("src/platform/system.cpp")
check("usbrndis_ingame_irx" in system, "system.cpp must pack usbrndis_ingame_irx into OPL_MODULE_ID_SMAP")
check("config->UsbNet = gSysUsbNet;" in system,
      "system.cpp must pass gSysUsbNet into EECoreConfig_t")

iopmgr = read("ee_core/src/iopmgr.c")
check("config->UsbNet & 1" in iopmgr, "iopmgr.c must load USBD for USB RNDIS in-game modes")

for rel in ("src/sources/ethsupport.cpp", "src/sources/httpsupport.cpp"):
    src = read(rel)
    check("IOPCORE_SKIP_DEV9" in src and "FAKE_MODULE_FLAG_USBD" in src,
          f"{rel} must set IOPCORE_SKIP_DEV9 and FAKE_MODULE_FLAG_USBD for USB RNDIS launches")

build_ed = read("tools/build_edition.py")
check('targets["usbrndis_ingame"]["exports_tab"] = "modules/network/smap-ingame/exports.tab"' in build_ed,
      "build_edition.py must export smap_driver table on usbrndis_ingame for RA")

if failed:
    sys.exit(1)
print("OK: USB tethering stage 1 + stage 2 checks passed")
