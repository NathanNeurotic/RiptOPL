#!/usr/bin/env python3
"""USBD checks the root-hub ports when the menu or a native USB game loads it.

A stick left plugged in across an IOP reboot gives the next USBD no root-hub interrupt, so it stays
missing until it is replugged. modules/usb/usbd-ra/src/usbd.c disables both root ports and runs the
root-hub change handler once after hcdInit(). Native USB uses the same path; pad-only games supply
additional options for reduced memory pools and skip the root-hub reset. The handler's own attach
resets one port at a time.
"""
import os
import re
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), '..', '..'))


def read(path):
    with open(os.path.join(ROOT, path), encoding='utf-8') as f:
        return f.read()


def fail(msg):
    sys.exit('FAIL: ' + msg)


usbd = read('modules/usb/usbd-ra/src/usbd.c')
m = re.search(r'if \(hcdInit\(\) == 0 && scanRootPorts\) \{\s*'
              r'memPool\.ohciRegs->HcRhPortStatus\[0\] = BIT\(PORT_CONNECTION\);\s*'
              r'memPool\.ohciRegs->HcRhPortStatus\[1\] = BIT\(PORT_CONNECTION\);\s*'
              r'usbdLock\(\);\s*handleRhsc\(\);\s*usbdUnlock\(\);\s*\}', usbd)
if not m:
    fail('USBD must re-enumerate the root hub for a menu or native USB load only')
if ('int scanRootPorts = argc < 2 || !strcmp(argv[1], "thpri=2,3");' not in usbd or
        not re.search(r'ParseOptionInput\(&SupportedArgs\[option\], pArgs\);\s*if \(i > 1\)\s*scanRootPorts = 0;', usbd)):
    fail('USBD must skip the root-port scan when the loader supplies additional pool options')
if usbd.count('hcdInit()') != 1 or 'BIT(PORT_RESET)' in usbd:
    fail('usbd.c should call hcdInit() once and leave port resets to the gated attach path')

system = read('src/platform/system.cpp')
if not re.search(r'sysLoadModuleBuffer\(&usbd_irx, size_usbd_irx, 0, NULL\);', system):
    fail('the menu no longer loads USBD without options: the root-port scan would not run there')

iopmgr = read('ee_core/src/iopmgr.c')
loads = re.findall(r'LoadOPLModule\(OPL_MODULE_ID_USBD, 0, (\w+), (\w+)\);', iopmgr)
if loads != [('usbd_args_len', 'usbd_args')]:
    fail('ee_core should load USBD once, from usbd_args')
if 'const char *usbd_args = "thpri=2,3";' not in iopmgr or 'int usbd_args_len = 11;' not in iopmgr:
    fail('native USB would miss the root-port scan without its expected USBD arguments')
if 'usbd_args = usbd_pad_args;' not in iopmgr or 'thpri=2,3\\0dev=' not in iopmgr:
    fail('pad-only games would no longer skip root-port re-enumeration')

print('OK: USBD scans the root ports once for the menu and native USB games; pad-only games skip it')
