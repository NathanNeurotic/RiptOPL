#!/usr/bin/env python3
"""Regression tests for the DS3/DS4 USB report transfer and the IOP alarm cancels.

ps2sdk's CancelAlarm() removes an alarm only when both the handler and its argument match the
SetAlarm() call, so a cancel with the wrong argument never cancels: the 200 ms timeout fires
later and signals the semaphore of whatever transfer runs next. The in-game driver also shared
one report buffer and one completion semaphore between both pads and the rumble/LED commands,
and started a new report transfer while a timed-out one was still queued on the same buffer
(belomaxorka/YAOPL 1ef5b49c, 4b1106e4, c4a82e95).
"""
import re
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PADEMU = ROOT / 'modules/pademu/ds34usb.c'
PADEMU_H = ROOT / 'modules/pademu/ds34usb.h'
MENU = ROOT / 'modules/ds34usb/iop/ds34usb.c'


def strip_comments(text):
    text = re.sub(r'/\*.*?\*/', '', text, flags=re.S)
    return re.sub(r'//[^\n]*', '', text)


def function(text, name):
    match = re.search(r'\n[^\n;{}]*\b' + name + r'\([^;{]*\)[^;{\n]*\n\{', text)
    assert match, name
    depth, i = 0, match.end() - 1
    while True:
        depth += {'{': 1, '}': -1}.get(text[i], 0)
        i += 1
        if depth == 0:
            return text[match.start():i]


def calls(text, name):
    """The arguments of every call to name, whitespace and a leading & dropped."""
    found = []
    for match in re.finditer(r'\b' + name + r'\s*\(', text):
        depth, i, args, arg = 1, match.end(), [], ''
        while depth:
            c = text[i]
            depth += {'(': 1, ')': -1}.get(c, 0)
            if (c == ',' and depth == 1) or depth == 0:
                args.append(re.sub(r'\s+', '', arg).lstrip('&'))
                arg = ''
            else:
                arg += c
            i += 1
        found.append(args)
    return found


class AlarmCancelTests(unittest.TestCase):
    def test_every_cancel_matches_a_set_alarm_in_the_same_file(self):
        checked = 0
        for path in sorted((ROOT / 'modules').rglob('*.c')):
            if 'tests' in path.parts:
                continue
            text = strip_comments(path.read_text(errors='replace'))
            cancels = [(args[0], args[1]) for args in calls(text, 'CancelAlarm')]
            if not cancels:
                continue
            sets = {(args[1], args[2]) for name in ('SetAlarm', 'iSetAlarm') for args in calls(text, name)}
            for cancel in cancels:
                checked += 1
                self.assertIn(cancel, sets,
                              f'{path.relative_to(ROOT)}: CancelAlarm{cancel} matches no SetAlarm, so it never cancels')
        self.assertGreater(checked, 10)

    def test_ds34usb_transfer_waits_cancel_their_own_alarm(self):
        for path in (PADEMU, MENU):
            body = function(strip_comments(path.read_text()), 'TransferWait')
            self.assertIn('SetAlarm(&cmd_timeout, timeout, (void *)sema)', body, path)
            self.assertIn('CancelAlarm(timeout, (void *)sema)', body, path)


class ReportTransferTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.text = strip_comments(PADEMU.read_text())
        cls.header = strip_comments(PADEMU_H.read_text())

    def test_each_pad_has_its_own_report_buffer_and_completion(self):
        self.assertRegex(self.text, r'static u8 data_buf\[MAX_PADS\]\[MAX_BUFFER_SIZE \+ 32\]')
        for field in ('int data_sema;', 'int data_result;', 'u8 data_pending;'):
            self.assertIn(field, self.header)
        self.assertNotIn('usb_resulCode', self.text)
        init = function(self.text, 'ds34usb_init')
        self.assertIn('ds34pad[pad].data_sema = CreateMutex(IOP_MUTEX_LOCKED);', init)
        self.assertIn('ds34pad[pad].data_sema < 0', init)

    def test_completion_is_recorded_per_pad(self):
        cb = function(self.text, 'usb_data_cb')
        self.assertIn('ds34pad[pad].data_result = resultCode;', cb)
        self.assertIn('ds34pad[pad].data_pending = 0;', cb)
        self.assertIn('SignalSema(ds34pad[pad].data_sema);', cb)
        self.assertNotIn('ds34pad[pad].sema', cb)

    def test_no_new_transfer_while_one_is_queued(self):
        body = function(self.text, 'ds34usb_get_data')
        self.assertNotIn('usb_buf', body)
        start = body.index('UsbInterruptTransfer(ds34pad[port].interruptEndp, data_buf[port]')
        guard = body.rindex('if (!ds34pad[port].data_pending)', 0, start)
        self.assertLess(body.index('ds34pad[port].data_pending = 1;', guard), start)
        self.assertIn('TransferWait(ds34pad[port].data_sema);', body)
        # A report is read only from a transfer that completed and succeeded.
        for read in re.finditer(r'readReport\(data_buf\[port\], port\);', body):
            condition = body[body.rindex('if (', 0, read.start()):read.start()]
            self.assertIn('data_result', condition)

    def test_ds3_enable_report_does_not_share_the_command_buffer(self):
        body = function(self.text, 'DS3USB_init')
        self.assertNotIn('usb_buf', body)
        self.assertIn('ds3_enable_report', body)
        self.assertRegex(self.text, r'static u8 ds3_enable_report\[\][^=]*= \{0x42, 0x0c, 0x00, 0x00\};')

    def test_release_forgets_the_queued_transfer(self):
        body = function(self.text, 'usb_release')
        self.assertIn('ds34pad[pad].data_pending = 0;', body)
        self.assertIn('PollSema(ds34pad[pad].data_sema);', body)


class GipTransferTests(unittest.TestCase):
    def test_completion_and_retries_are_connection_local(self):
        for path in (PADEMU, MENU):
            with self.subTest(path=path):
                text = strip_comments(path.read_text())
                state = re.findall(r"^static (?:const |volatile )?(?:u8|unsigned int|struct ds2report) gip_[^\n]+;$", text, re.M)
                state += re.findall(r"^static (?:const )?(?:u8|u16) xinput_(?:str|cfg)_[^\n]+;[^\n]*$", text, re.M)
                logic = "".join(function(text, name) for name in (
                    "usb_is_event_pad", "gip_callback_arg", "gip_callback_pad", "gip_out_cb", "gip_in_cb",
                    "gip_send_rumble", "gip_submit_init", "gip_init_cb", "xinput_led_cb", "xinput_magic_cb", "xinput_start",
                    "xinput_str_cb", "xinput_configure"))
                self.run_transfer_harness(path == MENU, "\n".join(state) + logic, text)

    def run_transfer_harness(self, menu, source, source_path_text):
        prefix = r'''
#include <assert.h>
#include <stdint.h>
#include <string.h>
#include "include/ds34common.h"

typedef uint8_t u8;
typedef uint16_t u16;
enum { MAX_BUFFER_SIZE = 64, MAX_PADS = PAD_COUNT, GIP = 5, XINPUT = 6, USB_RC_OK = 0, DS34USB_STATE_RUNNING = 8 };
static struct {
    int type, status, outEndp, controlEndp, vid, pid, analog_btn;
    u8 data_pending, lrum, rrum;
    struct ds2report ds2;
} ds34pad[MAX_PADS];
#define mips_memcpy memcpy
static void CpuSuspendIntr(int *state) { *state = 0; }
static void CpuResumeIntr(int state) { assert(state == 0); }
static void gip_init_cb(int, int, void *);
static void gip_send_rumble(int, u8, u8);
static int xinput_configure(int, void *);
static void gip_config_set(int result, int count, void *arg) { (void)result; (void)count; (void)arg; }

static int attempts, release_count, refuse;
static u8 *wire;
static unsigned wire_size;
static void *argument;
static void (*complete)(int, int, void *);
static void usb_release(int pad) { ds34pad[pad].status = 0; release_count++; }
enum { USB_DIR_IN = 128, USB_TYPE_VENDOR = 64, USB_RECIP_INTERFACE = 1, USB_REQ_GET_DESCRIPTOR = 6 };
static int strings, last_string, configs, skip_string;
static void (*on_str_refuse)(void);
static u8 xinput_magic_buf[MAX_PADS][20];
static int UsbControlTransfer(int endpoint, int type, int req, int value, int index, unsigned size, void *data,
                              void (*callback)(int, int, void *), void *arg)
{
    if (type == USB_DIR_IN) { // a string descriptor
        assert(endpoint == 23 && req == USB_REQ_GET_DESCRIPTOR && size == 64 && data && index == (value == 0x300 ? 0 : 0x409));
        if (on_str_refuse && value == 0x300) {
            void (*fn)(void) = on_str_refuse;
            on_str_refuse = NULL;
            fn();
            return 1;
        }
        if (refuse || value == skip_string)
            return 1;
        strings++;
        last_string = value;
        complete = callback;
        argument = arg;
        return USB_RC_OK;
    }
    assert(endpoint == 23 && type == 0xc1 && req == 1 && value == 0x100 && !index);
    assert(size == 20 && data == xinput_magic_buf[MAX_PADS - 1]);
    if (refuse) return 1;
    complete = callback;
    argument = arg;
    return USB_RC_OK;
}
static int UsbSetDeviceConfiguration(int endpoint, int value, void (*callback)(int, int, void *), void *arg)
{
    assert(endpoint == 23 && value == 7 && callback == gip_config_set && arg);
    configs++;
    return refuse;
}
static int UsbInterruptTransfer(int endpoint, void *data, unsigned size, void (*callback)(int, int, void *), void *arg)
{
    assert(endpoint == 91);
    attempts++;
    if (refuse)
        return 1;
    wire = data;
    wire_size = size;
    argument = arg;
    complete = callback;
    return USB_RC_OK;
}
'''
        test = r'''
// LEDRUM stores the levels, then sends them; the menu driver also re-sends them on completion.
#define RUMBLE(strong, weak) (ds34pad[P].lrum = (strong), ds34pad[P].rrum = (weak), gip_send_rumble(P, (strong), (weak)))

static void bump_p_generation(void) { gip_generation[MAX_PADS - 1] += MAX_PADS; }

int main(void)
{
    ds34pad[P].outEndp = 91;
    ds34pad[P].type = GIP;
    ds34pad[P].vid = 0x045e;
    ds34pad[P].pid = 0x02ea;

    assert(gip_submit_init(P) && attempts == 1 && wire_size == 5 && wire[2] == 0);
    complete(1, 0, argument);
    assert(attempts == 2 && wire[2] == 1 && !ds34pad[P].status);
    complete(USB_RC_OK, 5, argument);
    assert(attempts == 3 && wire[3] == 0x0f && wire[2] == 2 && !ds34pad[P].status);
    complete(USB_RC_OK, 5, argument);
    assert(ds34pad[P].status == DS34USB_STATE_RUNNING && !release_count);

    // The full-scale request is a value, never the invalid-cache sentinel.
    RUMBLE(0xFF, WEAK);
    assert(attempts == 4 && gip_rumble_inflight[P] && wire_size == 13 && wire[8] == 0xFF && wire[9] == 0xFF);
    void *older = argument;
    // A stop requested while that transfer is in flight, and the transfer fails: the callback sends the
    // stop (after the menu's unload, or while a game loads, nothing may poll again).
    RUMBLE(0, 0);
    assert(attempts == 4 && wire[8] == 0xFF);
    complete(1, 0, argument);
    assert(attempts == 5 && gip_rumble_inflight[P] && wire[8] == 0 && wire[9] == 0 && wire[12] == 0);
    complete(1, 0, argument); // the stop itself failed: same levels, so no loop on a dead pad
    assert(attempts == 5 && !gip_rumble_inflight[P]);
    int sent = attempts;
    RUMBLE(0xFF, WEAK);
    assert(attempts == sent + 1);
    complete(USB_RC_OK, 13, argument);
    assert(attempts == sent + 1 && !gip_rumble_inflight[P]);
    RUMBLE(0xFF, WEAK);
    assert(attempts == sent + 1);
    RUMBLE(0, 0);
    assert(attempts == sent + 2 && wire[8] == 0 && wire[9] == 0 && wire[12] == 0);

    // A change made while a transfer owns the buffer, and the transfer succeeds: it goes out as soon
    // as the transfer completes.
    RUMBLE(0x40, 0);
    assert(attempts == sent + 2);
    complete(USB_RC_OK, 13, argument);
    assert(attempts == sent + 3 && gip_rumble_inflight[P]);
    RUMBLE(0x40, 0);
    assert(attempts == sent + 3 && gip_rumble_inflight[P] && wire[8] == 0x40 && wire[9] == 0);

    // Simulate a reconnect while an old callback is queued.
    gip_generation[P] += MAX_PADS;
    complete(USB_RC_OK, 13, older);
    complete(1, 0, older);
    assert(gip_rumble_inflight[P] && attempts == sent + 3);
    PENDING = 1;
    gip_buf[P][0] = GIP_CMD_INPUT;
    gip_buf[P][4] = 0x10;
    gip_buf[P][6] = 0xff;
    gip_buf[P][7] = 0x03;
    gip_buf[P][11] = 0x80;
    memset(&REPORT, 0x55, sizeof(REPORT)); // a sentinel no report produces
    gip_in_cb(USB_RC_OK, GIP_INPUT_LEN, older);
    assert(PENDING && REPORT.nCross == 1 && REPORT.PressureL2 == 0x55 && REPORT.LeftStickX == 0x55);
    gip_in_cb(USB_RC_OK, GIP_INPUT_LEN, gip_callback_arg(P));
    assert(!PENDING && REPORT.nCross == 0 && REPORT.PressureL2 == 255 && REPORT.LeftStickX == 0);
    for (int other = 0; other < MAX_PADS; other++)
        assert(other == P || (!ds34pad[other].status && !gip_rumble_inflight[other]));

    // XInput (wired Xbox 360) pads share these paths with the Xbox 360 packets (Fgr-35, xpad.c).
    ds34pad[P].type = XINPUT;
    gip_rumble_inflight[P] = 0;
    gip_rumble_valid[P] = 0;
    sent = attempts;
    RUMBLE(0x80, WEAK);
    assert(attempts == sent + 1 && wire_size == XINPUT_RUMBLE_LEN && wire[0] == 0 && wire[1] == 8 && wire[3] == 0x80 && wire[4] == 0xFF);
    complete(USB_RC_OK, XINPUT_RUMBLE_LEN, argument);
    assert(!gip_rumble_inflight[P]);
    RUMBLE(0x80, WEAK);
    assert(attempts == sent + 1); // unchanged levels: nothing is sent
    memset(gip_buf[P], 0, sizeof(gip_buf[P]));
    gip_buf[P][1] = 0x14;
    gip_buf[P][3] = 0x10; // A
    gip_buf[P][4] = 0xFF; // LT
    gip_buf[P][7] = 0x80; // LX full left
    memset(&REPORT, 0x55, sizeof(REPORT)); // a sentinel: the GIP case above already left the expected values
    PENDING = 1;
    gip_in_cb(USB_RC_OK, 20, gip_callback_arg(P));
    assert(!PENDING && REPORT.nCross == 0 && REPORT.PressureL2 == 255 && REPORT.nL2 == 0 && REPORT.LeftStickX == 0);
    gip_buf[P][0] = 0x01; // an LED status report is not input
    gip_buf[P][1] = 0x03;
    gip_buf[P][3] = 0x00;
    PENDING = 1;
    memset(&REPORT, 0x55, sizeof(REPORT));
    gip_in_cb(USB_RC_OK, 3, gip_callback_arg(P));
    assert(!PENDING && REPORT.nCross == 1 && REPORT.LeftStickX == 0x55); // left as it was
    ds34pad[P].type = GIP;

    refuse = 1;
    gip_init_attempts[P] = 0;
    sent = attempts;
    assert(!gip_submit_init(P) && attempts == sent + 2);
    gip_init_cb(1, 0, gip_callback_arg(P));
    assert(release_count == 1);

    ds34pad[P].type = XINPUT;
    ds34pad[P].controlEndp = 23;
    refuse = 0;

    // The strings one at a time, and SET_CONFIGURATION only after the last (8BitDo 2dc8:3106).
    static const int order[] = {0x300, 0x302, 0x301, 0x303};
    xinput_cfg_value[P] = 7;
    xinput_str_step[P] = 0;
    assert(xinput_configure(P, gip_callback_arg(P)));
    for (int i = 0; i < 4; i++) {
        assert(strings == i + 1 && last_string == order[i] && !configs);
        complete(i == 1, 0, argument); // a failed one is skipped
    }
    assert(strings == 4 && configs == 1);
    skip_string = 0x302; // one that cannot be queued is skipped too
    xinput_str_step[P] = 0;
    assert(xinput_configure(P, gip_callback_arg(P)) && last_string == 0x300);
    complete(USB_RC_OK, 4, argument);
    assert(last_string == 0x301 && configs == 1);
    gip_generation[P] += MAX_PADS; // unplugged while a string is queued
    complete(1, 0, argument);
    assert(strings == 6 && configs == 1);
    // A disconnect during a refused descriptor stops further submits and does not release the replacement.
    void *live_arg = gip_callback_arg(P);
    int str_before = strings, cfg_before = configs, rel_before = release_count;
    skip_string = 0;
    on_str_refuse = bump_p_generation;
    xinput_str_step[P] = 0;
    assert(xinput_configure(P, live_arg) && strings == str_before && configs == cfg_before && release_count == rel_before);

    refuse = 1; // nothing can be queued: the slot is released
    xinput_str_step[P] = 0;
    assert(!xinput_configure(P, gip_callback_arg(P)));
    xinput_str_cb(1, 0, gip_callback_arg(P));
    assert(release_count == 2);
    refuse = 0;

    sent = attempts;
    xinput_start(P);
    assert(attempts == sent && !ds34pad[P].status);
    gip_generation[P] += MAX_PADS;
    complete(USB_RC_OK, 20, argument);
    assert(attempts == sent && !ds34pad[P].status);
    xinput_start(P);
    complete(1, 0, argument); // optional vendor read stalled
    assert(attempts == sent + 1 && wire_size == 3 && wire[2] == 6 + P && !ds34pad[P].status);
    gip_generation[P] += MAX_PADS;
    complete(USB_RC_OK, 3, argument);
    assert(!ds34pad[P].status);
    xinput_start(P);
    complete(USB_RC_OK, 20, argument);
    assert(attempts == sent + 2 && !ds34pad[P].status);
    complete(USB_RC_OK, 3, argument);
    assert(ds34pad[P].status & DS34USB_STATE_RUNNING);
    ds34pad[P].status = 0;
    refuse = 1;
    xinput_start(P);
    assert(attempts == sent + 3 && (ds34pad[P].status & DS34USB_STATE_RUNNING));
}
'''
        pads = int(re.search(r"^#define MAX_PADS\s+(\d+)", source_path_text, re.M).group(1))
        last = str(pads - 1)
        report = f"ds34pad[{last}].ds2" if menu else f"gip_ds2_raw[{last}]"
        pending = f"gip_pending[{last}]" if menu else f"ds34pad[{last}].data_pending"
        # The menu driver takes full-scale levels; PADEMU gets the DS2 small-motor flag (0/1).
        defines = (f"\n#define P {last}\n#define WEAK {'0xFF' if menu else '1'}\n")
        with tempfile.TemporaryDirectory(prefix="gip-transfer-") as directory:
            main = Path(directory) / "transfer.c"
            exe = Path(directory) / "transfer"
            main.write_text(prefix.replace("PAD_COUNT", str(pads)) + source + defines +
                            test.replace("REPORT", report).replace("PENDING", pending))
            subprocess.run(["gcc", "-std=gnu99", "-Wall", "-Wextra", "-Werror", "-I", str(ROOT),
                            str(main), "-o", str(exe)], check=True)
            subprocess.run([str(exe)], check=True)


class Ds4CloneStartTests(unittest.TestCase):
    def test_every_change_of_the_saved_setting_reaches_the_driver(self):
        source = strip_comments((ROOT / "src/ui/guigame.cpp").read_text())
        for name in ("guiGameSavePadEmuGlobalConfig", "guiGameRemoveGlobalSettings"):
            self.assertIn("padApplyDs4CloneFromConfig()", function(source, name))

    def test_a_driver_loaded_anew_gets_the_option_again(self):
        text = strip_comments((ROOT / "modules/ds34usb/ee/libds34usb.c").read_text())
        state = re.findall(r"^static u8 [^\n]+;", text, re.M)
        logic = "".join(function(text, name) for name in ("ds34usb_set_options", "ds34usb_init", "ds34usb_deinit"))
        prefix = r'''
#include <assert.h>
#include <stdint.h>
#include <time.h>
typedef uint8_t u8;
enum { DS34USB_BIND_RPC_ID = 1, DS34USB_OPTIONS = 9 };
static struct client { void *server; } ds34usb;
static int driver = -1; // what the loaded module has been told
static void nopdelay(void) {}
static int SifBindRpc(struct client *client, int id, int mode)
{
    assert(id == DS34USB_BIND_RPC_ID && !mode);
    client->server = client;
    return 0;
}
static int SifCallRpc(struct client *client, int number, int mode, u8 *send, int size, void *receive, int rsize, void *end, void *arg)
{
    assert(client->server && number == DS34USB_OPTIONS && !mode && size == 1 && !receive && !rsize && !end && !arg);
    driver = send[0];
    return 0;
}
'''
        test = r'''
int main(void)
{
    assert(ds34usb_init() == 1 && driver == 0);
    assert(ds34usb_set_options(1) == 1 && driver == 1);
    ds34usb_deinit(), driver = -1; // the NBD server's reset
    assert(ds34usb_init() == 1 && driver == 1);
    ds34usb_deinit(), driver = -1;
    assert(!ds34usb_set_options(0) && driver == -1); // changed while no driver is there
    assert(ds34usb_init() == 1 && driver == 0);
}
'''
        with tempfile.TemporaryDirectory(prefix="ds4-reload-") as directory:
            main = Path(directory) / "reload.c"
            exe = Path(directory) / "reload"
            main.write_text(prefix + "\n".join(state) + logic + test)
            subprocess.run(["gcc", "-std=gnu99", "-Wall", "-Wextra", "-Werror", str(main), "-o", str(exe)], check=True)
            subprocess.run([str(exe)], check=True)

    def test_the_menu_starts_a_waiting_pad_once_and_stops_when_it_is_released(self):
        text = strip_comments(MENU.read_text())
        state = re.findall(r"^static (?:u8|unsigned int) (?:ds4_|gip_generation)[^\n;]+;", text, re.M)
        logic = "".join(function(text, name) for name in (
            "gip_callback_arg", "gip_callback_pad", "ds4_init_cb", "ds4_init_out_cb", "ds4_init_step", "ds34usb_set_options"))
        prefix = r'''
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
typedef uint8_t u8;
enum { MAX_PADS = 2, DS3 = 0, DS4 = 4, USB_RC_OK = 0, DS34USB_STATE_CONFIGURED = 4, DS34USB_STATE_RUNNING = 8,
       REQ_USB_OUT = 0x21, REQ_USB_IN = 0xA1, USB_REQ_SET_IDLE = 10, USB_REQ_GET_REPORT = 1, HID_USB_GET_REPORT_FEATURE = 3,
       DS4_HID_REPORT_DESC_LEN = 507 };
static struct { int type, status, controlEndp, outEndp; u8 oldled[4]; } ds34pad[MAX_PADS];
static const u8 rgbled_patterns[MAX_PADS][2][3];
#define mips_memset memset
static void *gip_callback_arg(int pad);
static void ds4_init_step(int pad, void *arg);
static int meanwhile; // the look before which the USB thread gets to the end of pad 1's usb_config_set
static void CpuSuspendIntr(int *state)
{
    *state = 0;
    if (meanwhile && !--meanwhile) {
        ds34pad[1].status = DS34USB_STATE_CONFIGURED;
        ds4_init_step(1, gip_callback_arg(1));
    }
}
static void CpuResumeIntr(int state) { assert(!state); }
static int controls, reports;
static void (*complete)(int, int, void *);
static void *argument;
static int UsbControlTransfer(int endpoint, int type, int req, int value, int index, int size, void *data,
                              void (*callback)(int, int, void *), void *arg)
{
    (void)type, (void)req, (void)value, (void)index, (void)size, (void)data;
    assert(endpoint == 23);
    controls++, complete = callback, argument = arg;
    return USB_RC_OK;
}
static int UsbInterruptTransfer(int endpoint, void *data, int size, void (*callback)(int, int, void *), void *arg)
{
    assert(endpoint == 91 && data && size == 32 && callback && arg);
    reports++;
    return USB_RC_OK;
}
'''
        test = r'''
int main(void)
{
    ds34pad[0].type = DS3, ds34pad[0].status = DS34USB_STATE_CONFIGURED; // never touched
    ds34pad[1].type = DS4, ds34pad[1].controlEndp = 23, ds34pad[1].outEndp = 91;
    ds34usb_set_options(1);
    assert(!controls); // not configured yet: usb_config_set starts it
    ds34usb_set_options(0);
    ds34pad[1].status = DS34USB_STATE_CONFIGURED;
    ds34usb_set_options(0);
    assert(!controls);
    ds34usb_set_options(1);
    ds34usb_set_options(1); // the settings were saved again
    assert(controls == 1);
    while (!reports)
        complete(1, 0, argument); // a clone refuses requests it does not know: the start goes on
    assert(controls == 5 && reports == 1 && ds34pad[1].status == (DS34USB_STATE_CONFIGURED | DS34USB_STATE_RUNNING));
    ds34usb_set_options(0);
    ds34usb_set_options(1);
    assert(controls == 5 && reports == 1);

    ds4_init_stage[1] = 0; // a new connection, released in the middle of its start
    ds34pad[1].status = DS34USB_STATE_CONFIGURED;
    ds34usb_set_options(1);
    gip_generation[1] += MAX_PADS;
    ds34pad[1].status = 0;
    complete(USB_RC_OK, 0, argument);
    assert(controls == 6 && !ds34pad[1].status && ds34pad[0].status == DS34USB_STATE_CONFIGURED);

    ds4_init_stage[1] = 0; // a new connection that starts itself while the driver looks for waiting pads
    meanwhile = 2;
    ds34usb_set_options(1);
    assert(!meanwhile && controls == 7);
}
'''
        with tempfile.TemporaryDirectory(prefix="ds4-start-") as directory:
            main = Path(directory) / "start.c"
            exe = Path(directory) / "start"
            main.write_text(prefix + "\n".join(state) + logic + test)
            subprocess.run(["gcc", "-std=gnu99", "-Wall", "-Wextra", "-Werror", str(main), "-o", str(exe)], check=True)
            subprocess.run([str(exe)], check=True)


if __name__ == '__main__':
    unittest.main()
