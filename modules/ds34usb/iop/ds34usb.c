#include "types.h"
#include "loadcore.h"
#include "stdio.h"
#include "sifrpc.h"
#include "sysclib.h"
#include "usbd.h"
#include "usbd_macro.h"
#include "thbase.h"
#include "thsemap.h"
#include "intrman.h"
#include "ds34usb.h"

IRX_ID("ds34usb", 1, 1);

//#define DPRINTF(x...) printf(x)
#define DPRINTF(x...)

#define REQ_USB_OUT (USB_DIR_OUT | USB_TYPE_CLASS | USB_RECIP_INTERFACE)
#define REQ_USB_IN  (USB_DIR_IN | USB_TYPE_CLASS | USB_RECIP_INTERFACE)

#define MAX_PADS 2

static u8 output_01_report[] =
    {
        0x00,
        0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00,
        0x02,
        0xff, 0x27, 0x10, 0x00, 0x32,
        0xff, 0x27, 0x10, 0x00, 0x32,
        0xff, 0x27, 0x10, 0x00, 0x32,
        0xff, 0x27, 0x10, 0x00, 0x32,
        0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00};

static u8 led_patterns[][2] =
    {
        {0x1C, 0x02},
        {0x1A, 0x04},
        {0x16, 0x08},
        {0x0E, 0x10},
};

static u8 power_level[] =
    {
        0x00, 0x00, 0x02, 0x06, 0x0E, 0x1E};

static u8 rgbled_patterns[][2][3] =
    {
        {{0x00, 0x00, 0x10}, {0x00, 0x00, 0x7F}}, // light blue/blue
        {{0x00, 0x10, 0x00}, {0x00, 0x7F, 0x00}}, // light green/green/
        {{0x10, 0x10, 0x00}, {0x7F, 0x7F, 0x00}}, // light yellow/yellow
        {{0x00, 0x10, 0x10}, {0x00, 0x7F, 0x7F}}, // light cyan/cyan
};

static u8 link_key[] = // for ds4 authorisation
    {
        0x56, 0xE8, 0x81, 0x38, 0x08, 0x06, 0x51, 0x41,
        0xC0, 0x7F, 0x12, 0xAA, 0xD9, 0x66, 0x3C, 0xCE};

static u8 usb_buf[MAX_BUFFER_SIZE + 32] __attribute((aligned(4))) = {0};

// GIP pads: the power-on packet an Xbox One pad needs before it reports, a read buffer per pad, and
// whether a read is queued.
static const u8 gip_power_on[] = {GIP_CMD_POWER, GIP_OPT_INTERNAL, 0x00, 0x01, 0x00};
// Xbox One S pads (045e:02ea, 045e:0b00) need this follow-up packet after the power-on one (xpad.c).
static const u8 gip_s_init[] = {GIP_CMD_POWER, GIP_OPT_INTERNAL, 0x00, 0x0f, 0x06};
static u8 gip_buf[MAX_PADS][MAX_BUFFER_SIZE] __attribute((aligned(64)));
static volatile u8 gip_pending[MAX_PADS];
// Rumble state, per pad (see gip_send_rumble). Declared here so usb_release() can reset it.
static u8 gip_rumble_buf[MAX_PADS][16] __attribute__((aligned(64)));
static u8 gip_rumble_last[MAX_PADS][2];
static u8 gip_rumble_valid[MAX_PADS];
static unsigned int gip_generation[MAX_PADS];
static u8 gip_init_stage[MAX_PADS];
static u8 gip_init_attempts[MAX_PADS];
static volatile u8 gip_rumble_inflight[MAX_PADS];
static u8 gip_rumble_seq[MAX_PADS];
// XInput pads before SET_CONFIGURATION (see xinput_configure).
static u8 xinput_str_buf[MAX_PADS][64] __attribute__((aligned(64)));
static u8 xinput_str_step[MAX_PADS];
static u8 xinput_cfg_value[MAX_PADS];

int usb_probe(int devId);
int usb_connect(int devId);
int usb_disconnect(int devId);

static void usb_release(int pad);
static void usb_config_set(int result, int count, void *arg);
static void gip_config_set(int result, int count, void *arg);
static void *gip_callback_arg(int pad);
static void gip_arm(int pad);
static int xinput_configure(int pad, void *arg);

UsbDriver usb_driver = {NULL, NULL, "ds34usb", usb_probe, usb_connect, usb_disconnect};

static void DS3USB_init(int pad);
static void readReport(u8 *data, int pad);
static int LEDRumble(u8 *led, u8 lrum, u8 rrum, int pad);
static int Rumble(u8 lrum, u8 rrum, int pad);

ds34usb_device ds34pad[MAX_PADS];

// A GIP pad carries class 0xFF, subclass 0x47, protocol 0xD0 on its first interface.
static int usb_is_gip(const UsbInterfaceDescriptor *interface)
{
    return interface != NULL &&
           interface->bInterfaceClass == GIP_INTF_CLASS &&
           interface->bInterfaceSubClass == GIP_INTF_SUBCLASS &&
           interface->bInterfaceProtocol == GIP_INTF_PROTOCOL;
}

// A wired Xbox 360 pad carries class 0xFF, subclass 0x5D, protocol 0x01 on its first interface.
static int usb_is_xinput(const UsbInterfaceDescriptor *interface)
{
    return interface != NULL &&
           interface->bInterfaceClass == XINPUT_INTF_CLASS &&
           interface->bInterfaceSubClass == XINPUT_INTF_SUBCLASS &&
           interface->bInterfaceProtocol == XINPUT_INTF_PROTOCOL;
}

// GIP and XInput pads share the event-driven read, rumble and init paths below (the gip_* state).
static int usb_is_event_pad(int pad)
{
    return ds34pad[pad].type == GIP || ds34pad[pad].type == XINPUT;
}

// A composite device can place other descriptors before its first interface.
static UsbInterfaceDescriptor *ds34_find_interface(UsbConfigDescriptor *config)
{
    char *p, *end;

    // 9 = a configuration descriptor's wire length. sizeof(*config) is 10: the SDK struct is not packed,
    // so its u16 wTotalLength pads the tail, and comparing with it rejected every real pad.
    if (config == NULL || config->bLength < 9 || config->bLength > config->wTotalLength)
        return NULL;

    p = (char *)config + config->bLength;
    end = (char *)config + config->wTotalLength;
    while (end - p >= 2) {
        UsbInterfaceDescriptor *descriptor = (UsbInterfaceDescriptor *)p;
        if (descriptor->bLength < 2 || descriptor->bLength > end - p)
            return NULL;
        if (descriptor->bDescriptorType == USB_DT_INTERFACE)
            return descriptor->bLength >= sizeof(*descriptor) ? descriptor : NULL;
        p += descriptor->bLength;
    }
    return NULL;
}

int usb_probe(int devId)
{
    UsbDeviceDescriptor *device = NULL;
    UsbConfigDescriptor *gip_config;

    DPRINTF("DS34USB: probe: devId=%i\n", devId);

    device = (UsbDeviceDescriptor *)UsbGetDeviceStaticDescriptor(devId, NULL, USB_DT_DEVICE);
    if (device == NULL) {
        DPRINTF("DS34USB: Error - Couldn't get device descriptor\n");
        return 0;
    }

    gip_config = (UsbConfigDescriptor *)UsbGetDeviceStaticDescriptor(devId, device, USB_DT_CONFIG);
    if (gip_config != NULL) {
        UsbInterfaceDescriptor *first = ds34_find_interface(gip_config);
        if (usb_is_gip(first) || usb_is_xinput(first))
            return 1;
    }

    if (device->idVendor == DS34_VID && (device->idProduct == DS3_PID || device->idProduct == DS4_PID || device->idProduct == DS4_PID_SLIM
#ifdef DS5_ENABLE
                                         || device->idProduct == DS5_PID
#endif
                                         ))
        return 1;

    if (device->idVendor == SHANWAN_VID && device->idProduct == SHANWAN_PS3_PID)
        return 1;

    return 0;
}

// ---- DS4 clone start-up, in the order Linux uses (usbmon capture of the pad on a PC) ----------------
// SET_IDLE(0) -> GET_DESCRIPTOR(HID report) -> interrupt-IN polling may start -> feature reports
// 0x12/0xA3/0x02 -> output report 0x05. Off unless the PADEMU option is set: official pads start as before.
// Every step is chained from the USBD completion callback (nothing blocks inside a callback).
#ifndef USB_REQ_SET_IDLE
#define USB_REQ_SET_IDLE 0x0A
#endif
#ifndef USB_CLASS_HID
#define USB_CLASS_HID 0x03
#endif
#define DS4_HID_REPORT_DESC_LEN 507

// Defined further down; the start-up below checks its completion tokens with them.
static int gip_callback_pad(void *arg);
static void *gip_callback_arg(int pad);

static u8 ds4_clone_init;
static u8 ds4_hid_ifnum[MAX_PADS];
static u8 ds4_init_buf[MAX_PADS][512] __attribute__((aligned(64)));
static u8 ds4_init_stage[MAX_PADS]; // 0 from the connection until the start-up begins
// The start-up's own output report: it must not share usb_buf with the polling that stage 2 allows.
static u8 ds4_init_out_buf[MAX_PADS][32] __attribute__((aligned(64)));

static void ds4_init_step(int pad, void *arg);

static void ds4_init_cb(int resultCode, int bytes, void *arg)
{
    int pad = gip_callback_pad(arg);
    (void)resultCode;
    (void)bytes;

    if (pad < 0) // the pad was released or replaced since this transfer was queued
        return;

    ds4_init_step(pad, arg);
}

static void ds4_init_out_cb(int resultCode, int bytes, void *arg)
{
    (void)resultCode;
    (void)bytes;
    (void)arg;
}

static void ds4_init_step(int pad, void *arg)
{
    const int ifnum = ds4_hid_ifnum[pad];
    int state;

    for (;;) {
        int ret = -1;
        const unsigned int stage = ds4_init_stage[pad]++;

        switch (stage) {
            case 0: // SET_IDLE with duration 0 (indefinite), as the Linux HID driver sends it
                ret = UsbControlTransfer(ds34pad[pad].controlEndp, REQ_USB_OUT, USB_REQ_SET_IDLE,
                                         0x0000, ifnum, 0, NULL, ds4_init_cb, arg);
                break;
            case 1: // GET_DESCRIPTOR(HID report): 0x81 / 6 / 0x2200 / interface / 507
                ret = UsbControlTransfer(ds34pad[pad].controlEndp, 0x81, 0x06, 0x2200, ifnum,
                                         DS4_HID_REPORT_DESC_LEN, ds4_init_buf[pad], ds4_init_cb, arg);
                break;
            case 2: // the PC starts polling interrupt-IN here: let the game poll the pad
                // Token check and RUNNING store in one masked section: a release in between must not
                // leave a pad that is already gone marked RUNNING.
                CpuSuspendIntr(&state);
                if (gip_callback_pad(arg) != pad) {
                    CpuResumeIntr(state);
                    return;
                }
                // Any rumble update that runs before stage 6 must keep the lightbar on.
                ds34pad[pad].oldled[0] = rgbled_patterns[pad][1][0];
                ds34pad[pad].oldled[1] = rgbled_patterns[pad][1][1];
                ds34pad[pad].oldled[2] = rgbled_patterns[pad][1][2];
                ds34pad[pad].oldled[3] = 0;
                ds34pad[pad].status |= DS34USB_STATE_RUNNING;
                CpuResumeIntr(state);
                continue;
            case 3: // feature 0x12 (pairing info), 16 bytes
                ret = UsbControlTransfer(ds34pad[pad].controlEndp, REQ_USB_IN, USB_REQ_GET_REPORT,
                                         (HID_USB_GET_REPORT_FEATURE << 8) | 0x12, ifnum, 16,
                                         ds4_init_buf[pad], ds4_init_cb, arg);
                break;
            case 4: // feature 0xA3 (firmware info), 49 bytes
                ret = UsbControlTransfer(ds34pad[pad].controlEndp, REQ_USB_IN, USB_REQ_GET_REPORT,
                                         (HID_USB_GET_REPORT_FEATURE << 8) | 0xA3, ifnum, 49,
                                         ds4_init_buf[pad], ds4_init_cb, arg);
                break;
            case 5: // feature 0x02 (calibration), 37 bytes
                ret = UsbControlTransfer(ds34pad[pad].controlEndp, REQ_USB_IN, USB_REQ_GET_REPORT,
                                         (HID_USB_GET_REPORT_FEATURE << 8) | 0x02, ifnum, 37,
                                         ds4_init_buf[pad], ds4_init_cb, arg);
                break;
            case 6: // lightbar output report: own buffer, polling may already be using usb_buf
                mips_memset(ds4_init_out_buf[pad], 0, sizeof(ds4_init_out_buf[pad]));
                ds4_init_out_buf[pad][0] = 0x05;
                ds4_init_out_buf[pad][1] = 0x03; // rumble + lightbar, motors off
                ds4_init_out_buf[pad][6] = rgbled_patterns[pad][1][0];
                ds4_init_out_buf[pad][7] = rgbled_patterns[pad][1][1];
                ds4_init_out_buf[pad][8] = rgbled_patterns[pad][1][2];
                UsbInterruptTransfer(ds34pad[pad].outEndp, ds4_init_out_buf[pad], sizeof(ds4_init_out_buf[pad]),
                                     ds4_init_out_cb, arg);
                return;
            default:
                return;
        }

        if (ret == USB_RC_OK)
            return; // the next stage runs from the completion callback

        // Not even submitted: carry on, the start-up is best effort.
    }
}

// The DS4 lists its audio interfaces first; SET_IDLE and the feature reports address the HID one.
static u8 ds4_find_hid_ifnum(int devId, UsbInterfaceDescriptor *interface)
{
    while (interface != NULL) {
        UsbInterfaceDescriptor *next;
        if (interface->bInterfaceClass == USB_CLASS_HID)
            return interface->bInterfaceNumber;
        next = (UsbInterfaceDescriptor *)UsbGetDeviceStaticDescriptor(devId, interface, USB_DT_INTERFACE);
        if (next == NULL || next <= interface)
            break;
        interface = next;
    }
    return 0;
}

int usb_connect(int devId)
{
    int pad, epCount;
    UsbDeviceDescriptor *device;
    UsbConfigDescriptor *config;
    UsbInterfaceDescriptor *interface;
    UsbEndpointDescriptor *endpoint;

    DPRINTF("DS34USB: connect: devId=%i\n", devId);

    for (pad = 0; pad < MAX_PADS; pad++) {
        if (ds34pad[pad].devId == -1 && ds34pad[pad].enabled)
            break;
    }

    if (pad >= MAX_PADS) {
        DPRINTF("DS34USB: Error - only %d device allowed !\n", MAX_PADS);
        return 1;
    }

    PollSema(ds34pad[pad].sema);

    ds34pad[pad].devId = devId;

    ds34pad[pad].status = DS34USB_STATE_AUTHORIZED;

    ds34pad[pad].controlEndp = UsbOpenEndpoint(devId, NULL);

    device = (UsbDeviceDescriptor *)UsbGetDeviceStaticDescriptor(devId, NULL, USB_DT_DEVICE);
    config = (UsbConfigDescriptor *)UsbGetDeviceStaticDescriptor(devId, device, USB_DT_CONFIG);
    interface = ds34_find_interface(config);
    if (interface == NULL) {
        usb_release(pad);
        return 1;
    }

    ds34pad[pad].vid = device->idVendor;
    ds34pad[pad].pid = device->idProduct;

    if (usb_is_gip(interface)) {
        ds34pad[pad].type = GIP; // checked first: a GIP pad has no DS3/DS4 PID
        epCount = interface->bNumEndpoints - 1;
    } else if (usb_is_xinput(interface)) {
        ds34pad[pad].type = XINPUT; // checked by class, like GIP: XInput pads come from many vendors
        epCount = interface->bNumEndpoints - 1;
    } else if (device->idVendor == SHANWAN_VID && device->idProduct == SHANWAN_PS3_PID) {
        ds34pad[pad].type = SHANWAN;
        epCount = interface->bNumEndpoints - 1;
    } else if (device->idProduct == DS3_PID) {
        ds34pad[pad].type = DS3;
        epCount = interface->bNumEndpoints - 1;
#ifdef DS5_ENABLE
    } else if (device->idProduct == DS5_PID) {
        ds34pad[pad].type = DS5;
        epCount = 20;
#endif
    } else {
        ds34pad[pad].type = DS4;
        epCount = 20; // ds4 v2 returns interface->bNumEndpoints as 0
        ds4_hid_ifnum[pad] = ds4_find_hid_ifnum(devId, interface);
        ds4_init_stage[pad] = 0;
    }

    // An interface that reports no endpoints would leave epCount at -1, and the walk below would
    // then run past the descriptors. Branches that set a fixed count are not affected.
    if (epCount < 0) {
        usb_release(pad);
        return 1;
    }

    const char *configEnd = (const char *)config + config->wTotalLength;
    // A GIP or XInput pad's endpoints belong to its first interface: never take one from the next interface
    // (an Xbox 360 pad lists its headset and security interfaces after it). The DS4 keeps its endpoints past
    // later interfaces, so the limit is theirs alone.
    if (usb_is_event_pad(pad)) {
        const char *next = (const char *)UsbGetDeviceStaticDescriptor(devId, interface, USB_DT_INTERFACE);
        if (next != NULL && next < configEnd)
            configEnd = next;
    }
    endpoint = (UsbEndpointDescriptor *)UsbGetDeviceStaticDescriptor(devId, interface, USB_DT_ENDPOINT);

    while (endpoint != NULL && epCount-- >= 0) {
        const char *start = (const char *)endpoint;
        if (start >= configEnd || configEnd - start < sizeof(*endpoint) || endpoint->bLength < sizeof(*endpoint))
            break;
        if (endpoint->bmAttributes == USB_ENDPOINT_XFER_INT) {
            if ((endpoint->bEndpointAddress & USB_ENDPOINT_DIR_MASK) == USB_DIR_IN && ds34pad[pad].interruptEndp < 0) {
                ds34pad[pad].interruptEndp = UsbOpenEndpointAligned(devId, endpoint);
                DPRINTF("DS34USB: register Event endpoint id =%i addr=%02X packetSize=%i\n", ds34pad[pad].interruptEndp, endpoint->bEndpointAddress, (unsigned short int)endpoint->wMaxPacketSizeHB << 8 | endpoint->wMaxPacketSizeLB);
            }
            if ((endpoint->bEndpointAddress & USB_ENDPOINT_DIR_MASK) == USB_DIR_OUT && ds34pad[pad].outEndp < 0) {
                ds34pad[pad].outEndp = UsbOpenEndpointAligned(devId, endpoint);
                DPRINTF("DS34USB: register Output endpoint id =%i addr=%02X packetSize=%i\n", ds34pad[pad].outEndp, endpoint->bEndpointAddress, (unsigned short int)endpoint->wMaxPacketSizeHB << 8 | endpoint->wMaxPacketSizeLB);
            }
        }

        endpoint = (UsbEndpointDescriptor *)UsbGetDeviceStaticDescriptor(devId, endpoint, USB_DT_ENDPOINT);
    }

    // The clone is never sent an output report, so it needs only its input endpoint.
    if (ds34pad[pad].interruptEndp < 0 || (ds34pad[pad].outEndp < 0 && ds34pad[pad].type != SHANWAN)) {
        usb_release(pad);
        return 1;
    }

    ds34pad[pad].status |= DS34USB_STATE_CONNECTED;

    int queued;
    if (ds34pad[pad].type == XINPUT) { // the string descriptors first
        xinput_cfg_value[pad] = config->bConfigurationValue;
        xinput_str_step[pad] = 0;
        queued = xinput_configure(pad, gip_callback_arg(pad));
    } else {
        queued = UsbSetDeviceConfiguration(ds34pad[pad].controlEndp, config->bConfigurationValue,
                                           usb_is_event_pad(pad) ? gip_config_set : usb_config_set,
                                           usb_is_event_pad(pad) ? gip_callback_arg(pad) : (void *)pad) == USB_RC_OK;
    }
    if (!queued) {
        // Nothing will call usb_config_set, so the slot would stay occupied forever.
        SignalSema(ds34pad[pad].sema);
        usb_release(pad);
        return 1;
    }
    SignalSema(ds34pad[pad].sema);

    return 0;
}

int usb_disconnect(int devId)
{
    u8 pad;

    DPRINTF("DS34USB: disconnect: devId=%i\n", devId);

    for (pad = 0; pad < MAX_PADS; pad++) {
        if (ds34pad[pad].devId == devId)
            break;
    }

    if (pad < MAX_PADS)
        usb_release(pad);

    return 0;
}

static void usb_release(int pad)
{
    PollSema(ds34pad[pad].sema);

    // An already-queued completion must not publish into a later connection.
    gip_generation[pad] += MAX_PADS;
    ds34pad[pad].status = DS34USB_STATE_DISCONNECTED;

    if (ds34pad[pad].interruptEndp >= 0)
        UsbCloseEndpoint(ds34pad[pad].interruptEndp);

    if (ds34pad[pad].outEndp >= 0)
        UsbCloseEndpoint(ds34pad[pad].outEndp);

    ds34pad[pad].controlEndp = -1;
    ds34pad[pad].interruptEndp = -1;
    ds34pad[pad].outEndp = -1;
    ds34pad[pad].devId = -1;
    gip_pending[pad] = 0;
    gip_rumble_inflight[pad] = 0;
    gip_rumble_valid[pad] = 0;
    gip_rumble_seq[pad] = 0;
    // A replacement pad must not start with this one's motor levels.
    ds34pad[pad].lrum = 0;
    ds34pad[pad].rrum = 0;

    SignalSema(ds34pad[pad].sema);
}

// 0 only once a report transfer has completed without error: ds34usb_get_data() resets it after each
// read, and it starts unset, so a first transfer that times out never parses the untouched buffer
// (all zeros, which the ShanWan parser would read as d-pad Up with both sticks at 0).
static int usb_resulCode = 1;

static void usb_data_cb(int resultCode, int bytes, void *arg)
{
    int pad = (int)arg;

    // DPRINTF("DS34USB: usb_data_cb: res %d, bytes %d, arg %p \n", resultCode, bytes, arg);

    usb_resulCode = resultCode;

    SignalSema(ds34pad[pad].sema);
}

static void usb_cmd_cb(int resultCode, int bytes, void *arg)
{
    int pad = (int)arg;

    // DPRINTF("DS34USB: usb_cmd_cb: res %d, bytes %d, arg %p \n", resultCode, bytes, arg);

    SignalSema(ds34pad[pad].cmd_sema);
}

static void *gip_callback_arg(int pad)
{
    return (void *)(uintptr_t)(gip_generation[pad] | pad);
}

static int gip_callback_pad(void *arg)
{
    const unsigned int token = (uintptr_t)arg;
    const int pad = token % MAX_PADS;
    return token == (gip_generation[pad] | pad) ? pad : -1;
}

static void gip_config_set(int result, int count, void *arg)
{
    int pad = gip_callback_pad(arg);
    if (pad >= 0)
        usb_config_set(result, count, (void *)pad);
}

static void gip_send_rumble(int pad, u8 strong, u8 weak);

static void gip_out_cb(int resultCode, int bytes, void *arg)
{
    int state, resend = 0;
    CpuSuspendIntr(&state);
    int pad = gip_callback_pad(arg);
    if (pad >= 0) {
        // GIP packs the motors at bytes 8/9 of a 13-byte packet, XInput at 3/4 of an 8-byte one.
        const int at = ds34pad[pad].type == XINPUT ? 3 : 8;
        gip_rumble_valid[pad] = resultCode == USB_RC_OK && bytes == (ds34pad[pad].type == XINPUT ? XINPUT_RUMBLE_LEN : 13);
        if (gip_rumble_valid[pad]) {
            gip_rumble_last[pad][0] = gip_rumble_buf[pad][at];
            gip_rumble_last[pad][1] = gip_rumble_buf[pad][at + 1];
        }
        gip_rumble_inflight[pad] = 0;
        // Levels that changed while this transfer owned the buffer -- above all the stop sent on unload, after
        // which nothing polls -- go out now, even if this transfer failed. A failed packet that already carried
        // the current levels is left to the next poll, so a dead pad cannot loop here.
        resend = gip_rumble_valid[pad] || gip_rumble_buf[pad][at] != ds34pad[pad].lrum ||
                 gip_rumble_buf[pad][at + 1] != ds34pad[pad].rrum;
    }
    CpuResumeIntr(state);
    if (resend)
        gip_send_rumble(pad, ds34pad[pad].lrum, ds34pad[pad].rrum);
}

// A GIP pad reports on its own schedule, and only when its state changes, so one read is queued per
// poll (see ds34usb_get_data) and the completion only parses the report. Nothing waits on USB, which
// keeps the menu responsive even while the pad is idle.
static void gip_in_cb(int resultCode, int bytes, void *arg)
{
    struct ds2report snapshot;
    int state;

    CpuSuspendIntr(&state);
    int pad = gip_callback_pad(arg);
    if (pad >= 0) {
        // Keep ownership of the input buffer until the whole report is copied.
        if (ds34pad[pad].type == XINPUT) {
            // Type 0x00 is the input report; 0x01 (LED) and 0x03 (rumble) status reports are skipped.
            if (resultCode == USB_RC_OK && bytes >= XINPUT_INPUT_LEN && gip_buf[pad][0] == 0x00 && gip_buf[pad][1] >= XINPUT_INPUT_LEN) {
                translate_pad_xinput(gip_buf[pad], &snapshot);
                mips_memcpy(&ds34pad[pad].ds2, &snapshot, sizeof(snapshot));
            }
        } else if (resultCode == USB_RC_OK && bytes >= GIP_INPUT_LEN && gip_buf[pad][0] == GIP_CMD_INPUT) {
            translate_pad_gip(gip_buf[pad], &snapshot);
            mips_memcpy(&ds34pad[pad].ds2, &snapshot, sizeof(snapshot));
        }
        gip_pending[pad] = 0;
    }
    CpuResumeIntr(state);
}

// Vibration for a GIP pad: GIP_CMD_RUMBLE 0x09, nine payload bytes, motors 0x0F, strong motor at
// payload byte 4 and weak at byte 5 (as xpad.c); for an XInput pad, the 8-byte Xbox 360 report.
// Sent only when the values change.
// Per-pad buffer and in-flight flag (declared near the top): a single shared buffer would be
// overwritten by a second pad (or a rapid update) while USBD is still transmitting it.
static void gip_send_rumble(int pad, u8 strong, u8 weak)
{
    int ret;

    if (!usb_is_event_pad(pad) || ds34pad[pad].outEndp < 0 || !(ds34pad[pad].status & DS34USB_STATE_RUNNING))
        return;
    // Claimed with interrupts off: the completion callback sends too (gip_out_cb).
    int state;
    CpuSuspendIntr(&state);
    if ((gip_rumble_valid[pad] && gip_rumble_last[pad][0] == strong && gip_rumble_last[pad][1] == weak) ||
        gip_rumble_inflight[pad]) { // unchanged, or a prior transfer still owns the buffer
        CpuResumeIntr(state);
        return;
    }
    gip_rumble_inflight[pad] = 1;
    CpuResumeIntr(state);

    for (int i = 0; i < 16; i++)
        gip_rumble_buf[pad][i] = 0;
    if (ds34pad[pad].type == XINPUT) {
        // Xbox 360: 0x00, length 8, then the big (left) and small (right) motor levels (xpad.c).
        gip_rumble_buf[pad][1] = XINPUT_RUMBLE_LEN;
        gip_rumble_buf[pad][3] = strong;
        gip_rumble_buf[pad][4] = weak;
        ret = UsbInterruptTransfer(ds34pad[pad].outEndp, gip_rumble_buf[pad], XINPUT_RUMBLE_LEN, gip_out_cb, gip_callback_arg(pad));
        if (ret != USB_RC_OK)
            gip_rumble_inflight[pad] = 0;
        return;
    }
    gip_rumble_buf[pad][0] = 0x09;                  /* GIP_CMD_RUMBLE */
    gip_rumble_buf[pad][2] = gip_rumble_seq[pad]++; /* sequence: firmware drops repeated numbers */
    gip_rumble_buf[pad][3] = 0x09;                  /* payload length */
    gip_rumble_buf[pad][5] = 0x0F;                  /* all motors */
    gip_rumble_buf[pad][8] = strong;
    gip_rumble_buf[pad][9] = weak;
    gip_rumble_buf[pad][10] = 0xFF;                           /* on-duration */
    gip_rumble_buf[pad][12] = (strong || weak) ? 0xEB : 0x00; /* repeat: sustain until next packet */

    ret = UsbInterruptTransfer(ds34pad[pad].outEndp, gip_rumble_buf[pad], 13, gip_out_cb, gip_callback_arg(pad));
    if (ret != USB_RC_OK)
        gip_rumble_inflight[pad] = 0;
}

static void gip_arm(int pad)
{
    if (gip_pending[pad] || ds34pad[pad].interruptEndp < 0 || !(ds34pad[pad].status & DS34USB_STATE_RUNNING))
        return;

    gip_pending[pad] = 1;
    if (UsbInterruptTransfer(ds34pad[pad].interruptEndp, gip_buf[pad], MAX_BUFFER_SIZE, gip_in_cb, gip_callback_arg(pad)) != USB_RC_OK)
        gip_pending[pad] = 0;
}

static void gip_init_cb(int resultCode, int bytes, void *arg);

static int gip_submit_init(int pad)
{
    u8 *out = gip_rumble_buf[pad]; // the rumble path is disabled until RUNNING
    const u8 *packet = gip_init_stage[pad] == 0 ? gip_power_on : gip_s_init;

    while (gip_init_attempts[pad] < 2) {
        int result;
        gip_init_attempts[pad]++;
        mips_memcpy(out, packet, sizeof(gip_power_on));
        out[2] = gip_rumble_seq[pad]++;
        result = UsbInterruptTransfer(ds34pad[pad].outEndp, out, sizeof(gip_power_on), gip_init_cb, gip_callback_arg(pad));
        if (result == USB_RC_OK)
            return 1;
    }
    return 0;
}

static void gip_init_cb(int resultCode, int bytes, void *arg)
{
    int state;

    // The token check and the RUNNING store happen with interrupts off, like the other GIP completions:
    // a disconnect in between would otherwise leave a released slot marked RUNNING.
    CpuSuspendIntr(&state);
    int pad = gip_callback_pad(arg);
    if (pad < 0) {
        CpuResumeIntr(state);
        return;
    }

    if (resultCode == USB_RC_OK && bytes == sizeof(gip_power_on)) {
        const int oneS = ds34pad[pad].vid == 0x045e && (ds34pad[pad].pid == 0x02ea || ds34pad[pad].pid == 0x0b00);
        if (!oneS || gip_init_stage[pad] != 0) {
            ds34pad[pad].status |= DS34USB_STATE_RUNNING;
            CpuResumeIntr(state);
            return;
        }
        gip_init_stage[pad] = 1;
        gip_init_attempts[pad] = 0;
    }
    CpuResumeIntr(state);

    if (!gip_submit_init(pad))
        usb_release(pad);
}

// XInput pads. PCs read a device's string descriptors before they configure it, and the 8BitDo Ultimate C
// 2.4G receiver (2dc8:3106) relies on that: it never answers a SET_CONFIGURATION sent without them. One
// request at a time; one that is refused or fails is skipped.
static const u16 xinput_str_req[] = {0x0300, 0x0302, 0x0301, 0x0303}; // languages, product, manufacturer, serial

static void xinput_str_cb(int resultCode, int bytes, void *arg)
{
    int state;
    (void)resultCode;
    (void)bytes;

    CpuSuspendIntr(&state);
    int pad = gip_callback_pad(arg);
    CpuResumeIntr(state);
    if (pad < 0) // disconnected meanwhile
        return;
    if (!xinput_configure(pad, arg))
        usb_release(pad);
}

// Queues the next string descriptor, or SET_CONFIGURATION after the last one.
// Returns 1 if a request was queued or the token became stale; 0 if nothing could be queued for the live slot.
static int xinput_configure(int pad, void *arg)
{
    int state;
    for (;;) {
        CpuSuspendIntr(&state);
        if (gip_callback_pad(arg) != pad) {
            CpuResumeIntr(state);
            return 1; // disconnected meanwhile: leave any replacement untouched
        }
        const int step = xinput_str_step[pad];
        const int endpoint = ds34pad[pad].controlEndp;
        const u8 cfg = xinput_cfg_value[pad];
        if (step < (int)(sizeof(xinput_str_req) / sizeof(xinput_str_req[0]))) {
            xinput_str_step[pad] = step + 1;
            CpuResumeIntr(state);
            if (UsbControlTransfer(endpoint, USB_DIR_IN, USB_REQ_GET_DESCRIPTOR, xinput_str_req[step],
                                   step ? 0x0409 : 0, sizeof(xinput_str_buf[pad]), xinput_str_buf[pad], xinput_str_cb, arg) == USB_RC_OK)
                return 1;
            continue;
        }
        CpuResumeIntr(state);
        if (UsbSetDeviceConfiguration(endpoint, cfg, gip_config_set, arg) == USB_RC_OK)
            return 1;
        CpuSuspendIntr(&state);
        const int stillLive = (gip_callback_pad(arg) == pad);
        CpuResumeIntr(state);
        return stillLive ? 0 : 1;
    }
}

// Once configured: XInput clones want a vendor control read before they report (xpad.c's "magic message");
// the LED packet then lights the player number. A Microsoft pad needs neither, so their results do not
// matter: the pad runs once the LED packet completes, or at once if it could not be queued.
static u8 xinput_magic_buf[MAX_PADS][20] __attribute__((aligned(64)));

static void xinput_led_cb(int resultCode, int bytes, void *arg)
{
    int state;
    (void)resultCode;
    (void)bytes;

    CpuSuspendIntr(&state); // as gip_init_cb: a disconnect must not leave a released slot RUNNING
    int pad = gip_callback_pad(arg);
    if (pad >= 0) {
        ds34pad[pad].status |= DS34USB_STATE_RUNNING;
    }
    CpuResumeIntr(state);
}

// Control and interrupt endpoints complete independently. Start the LED
// only after the optional vendor read finishes, even if the pad stalled it.
static void xinput_magic_cb(int resultCode, int bytes, void *arg)
{
    int state;
    (void)resultCode;
    (void)bytes;
    CpuSuspendIntr(&state);
    int pad = gip_callback_pad(arg);
    if (pad < 0) {
        CpuResumeIntr(state);
        return;
    }
    int endpoint = ds34pad[pad].outEndp;
    u8 *out = gip_rumble_buf[pad]; // the rumble path is disabled until RUNNING
    out[0] = 0x01;                 // LED command
    out[1] = XINPUT_LED_LEN;
    out[2] = 0x06 + pad; // 6..9: player 1..4 lit
    CpuResumeIntr(state);
    if (UsbInterruptTransfer(endpoint, out, XINPUT_LED_LEN, xinput_led_cb, arg) != USB_RC_OK)
        xinput_led_cb(USB_RC_OK, 0, arg);
}

static void xinput_start(int pad)
{
    void *arg = gip_callback_arg(pad);
    if (UsbControlTransfer(ds34pad[pad].controlEndp, USB_DIR_IN | USB_TYPE_VENDOR | USB_RECIP_INTERFACE, 0x01, 0x0100, 0,
                           sizeof(xinput_magic_buf[pad]), xinput_magic_buf[pad], xinput_magic_cb, arg) != USB_RC_OK)
        xinput_magic_cb(USB_RC_OK, 0, arg);
}

static void usb_config_set(int result, int count, void *arg)
{
    int pad = (int)arg;
    u8 led[4];

    PollSema(ds34pad[pad].sema);

    if (result != USB_RC_OK) {
        // Configuration failed: free the slot rather than leaving it half-initialised.
        SignalSema(ds34pad[pad].sema);
        usb_release(pad);
        return;
    }

    ds34pad[pad].status |= DS34USB_STATE_CONFIGURED;

    if (ds34pad[pad].type == GIP) {
        // An Xbox One pad stays silent until it gets the power-on packet. No LED or rumble reports.
        u8 zero[GIP_INPUT_LEN];
        int i;
        for (i = 0; i < GIP_INPUT_LEN; i++)
            zero[i] = 0;
        translate_pad_gip(zero, &ds34pad[pad].ds2); // neutral until the first report arrives

        gip_init_stage[pad] = 0;
        gip_init_attempts[pad] = 0;
        SignalSema(ds34pad[pad].sema);
        if (!gip_submit_init(pad))
            usb_release(pad);
        return;
    }

    if (ds34pad[pad].type == XINPUT) {
        u8 zero[XINPUT_INPUT_LEN];
        int i;
        for (i = 0; i < XINPUT_INPUT_LEN; i++)
            zero[i] = 0;
        translate_pad_xinput(zero, &ds34pad[pad].ds2); // neutral until the first report arrives
        SignalSema(ds34pad[pad].sema);
        xinput_start(pad);
        return;
    }

    if (ds34pad[pad].type == SHANWAN) {
        // It answers neither the DS3 enable report nor the LED/rumble report, and sending them can
        // stall the bus for the USB storage that shares it (freergam3r). It reports without them.
        ds34pad[pad].status |= DS34USB_STATE_RUNNING;
        SignalSema(ds34pad[pad].sema);
        return;
    }

    if (ds34pad[pad].type == DS4 && ds4_clone_init) {
        SignalSema(ds34pad[pad].sema);
        ds4_init_step(pad, gip_callback_arg(pad));
        return;
    }

    if (ds34pad[pad].type == DS3) {
        DS3USB_init(pad);
        DelayThread(10000);
        led[0] = led_patterns[pad][1];
        led[3] = 0;
    } else if (ds34pad[pad].type == DS4 || ds34pad[pad].type == DS5) {
        led[0] = rgbled_patterns[pad][1][0];
        led[1] = rgbled_patterns[pad][1][1];
        led[2] = rgbled_patterns[pad][1][2];
        led[3] = 0;
    }

    LEDRumble(led, 0, 0, pad);
    DelayThread(20000);

    ds34pad[pad].status |= DS34USB_STATE_RUNNING;

    SignalSema(ds34pad[pad].sema);
}

static void DS3USB_init(int pad)
{
    usb_buf[0] = 0x42;
    usb_buf[1] = 0x0c;
    usb_buf[2] = 0x00;
    usb_buf[3] = 0x00;

    UsbControlTransfer(ds34pad[pad].controlEndp, REQ_USB_OUT, USB_REQ_SET_REPORT, (HID_USB_GET_REPORT_FEATURE << 8) | 0xF4, 0, 4, usb_buf, NULL, NULL);
}

static void readReport(u8 *data, int pad)
{
    // GIP pads are parsed in gip_in_cb (under an interrupt mask), not here.
    if (ds34pad[pad].type == SHANWAN) { // no report ID: data[0] is a button byte and can be 0
        translate_pad_shanwan(data, &ds34pad[pad].ds2);
        return;
    }

    if (data[0]) {

        if (ds34pad[pad].type == DS3) {
            struct ds3report *report;

            report = (struct ds3report *)&data[2];

            ds34pad[pad].data[0] = ~report->ButtonStateL;
            ds34pad[pad].data[1] = ~report->ButtonStateH;

            ds34pad[pad].data[2] = report->RightStickX; // rx
            ds34pad[pad].data[3] = report->RightStickY; // ry
            ds34pad[pad].data[4] = report->LeftStickX;  // lx
            ds34pad[pad].data[5] = report->LeftStickY;  // ly

            ds34pad[pad].data[6] = report->PressureRight; // right
            ds34pad[pad].data[7] = report->PressureLeft;  // left
            ds34pad[pad].data[8] = report->PressureUp;    // up
            ds34pad[pad].data[9] = report->PressureDown;  // down

            ds34pad[pad].data[10] = report->PressureTriangle; // triangle
            ds34pad[pad].data[11] = report->PressureCircle;   // circle
            ds34pad[pad].data[12] = report->PressureCross;    // cross
            ds34pad[pad].data[13] = report->PressureSquare;   // square

            ds34pad[pad].data[14] = report->PressureL1; // L1
            ds34pad[pad].data[15] = report->PressureR1; // R1
            ds34pad[pad].data[16] = report->PressureL2; // L2
            ds34pad[pad].data[17] = report->PressureR2; // R2

            if (report->PSButton && report->Power != 0xEE) // display battery level
                ds34pad[pad].oldled[0] = power_level[report->Power];
            else
                ds34pad[pad].oldled[0] = led_patterns[pad][1];

            if (report->Power == 0xEE) // charging
                ds34pad[pad].oldled[3] = 1;
            else
                ds34pad[pad].oldled[3] = 0;

        } else if (ds34pad[pad].type == DS4) {
            struct ds4report *report;
            u8 up = 0, down = 0, left = 0, right = 0;

            report = (struct ds4report *)data;

            switch (report->Dpad) {
                case 0:
                    up = 1;
                    break;
                case 1:
                    up = 1;
                    right = 1;
                    break;
                case 2:
                    right = 1;
                    break;
                case 3:
                    down = 1;
                    right = 1;
                    break;
                case 4:
                    down = 1;
                    break;
                case 5:
                    down = 1;
                    left = 1;
                    break;
                case 6:
                    left = 1;
                    break;
                case 7:
                    up = 1;
                    left = 1;
                    break;
                case 8:
                    up = 0;
                    down = 0;
                    left = 0;
                    right = 0;
                    break;
            }

            if (report->TPad) {
                if (!report->nFinger1Active) {
                    if (report->Finger1X < 960)
                        report->Share = 1;
                    else
                        report->Option = 1;
                }

                if (!report->nFinger2Active) {
                    if (report->Finger2X < 960)
                        report->Share = 1;
                    else
                        report->Option = 1;
                }
            }

            ds34pad[pad].data[0] = ~(report->Share | report->L3 << 1 | report->R3 << 2 | report->Option << 3 | up << 4 | right << 5 | down << 6 | left << 7);
            ds34pad[pad].data[1] = ~(report->L2 | report->R2 << 1 | report->L1 << 2 | report->R1 << 3 | report->Triangle << 4 | report->Circle << 5 | report->Cross << 6 | report->Square << 7);

            ds34pad[pad].data[2] = report->RightStickX; // rx
            ds34pad[pad].data[3] = report->RightStickY; // ry
            ds34pad[pad].data[4] = report->LeftStickX;  // lx
            ds34pad[pad].data[5] = report->LeftStickY;  // ly

            ds34pad[pad].data[6] = right * 255; // right
            ds34pad[pad].data[7] = left * 255;  // left
            ds34pad[pad].data[8] = up * 255;    // up
            ds34pad[pad].data[9] = down * 255;  // down

            ds34pad[pad].data[10] = report->Triangle * 255; // triangle
            ds34pad[pad].data[11] = report->Circle * 255;   // circle
            ds34pad[pad].data[12] = report->Cross * 255;    // cross
            ds34pad[pad].data[13] = report->Square * 255;   // square

            ds34pad[pad].data[14] = report->L1 * 255;   // L1
            ds34pad[pad].data[15] = report->R1 * 255;   // R1
            ds34pad[pad].data[16] = report->PressureL2; // L2
            ds34pad[pad].data[17] = report->PressureR2; // R2

            if (report->PSButton) { // display battery level
                ds34pad[pad].oldled[0] = report->Battery;
                ds34pad[pad].oldled[1] = 0;
                ds34pad[pad].oldled[2] = 0;
            } else {
                ds34pad[pad].oldled[0] = rgbled_patterns[pad][1][0];
                ds34pad[pad].oldled[1] = rgbled_patterns[pad][1][1];
                ds34pad[pad].oldled[2] = rgbled_patterns[pad][1][2];
            }

            if (report->Power != 0xB && report->Usb_plugged) // charging
                ds34pad[pad].oldled[3] = 1;
            else
                ds34pad[pad].oldled[3] = 0;
        }
#ifdef DS5_ENABLE
        else if (ds34pad[pad].type == DS5) {
            struct ds5report *report;
            u8 up = 0, down = 0, left = 0, right = 0;
            u8 battery_level;
            u8 power_state;

            // DS5 reports come directly at data[0], no offset needed (differs from DS3)
            report = (struct ds5report *)data;

            switch (report->Dpad) {
                case 0:
                    up = 1;
                    break;
                case 1:
                    up = 1;
                    right = 1;
                    break;
                case 2:
                    right = 1;
                    break;
                case 3:
                    down = 1;
                    right = 1;
                    break;
                case 4:
                    down = 1;
                    break;
                case 5:
                    down = 1;
                    left = 1;
                    break;
                case 6:
                    left = 1;
                    break;
                case 7:
                    up = 1;
                    left = 1;
                    break;
                case 8:
                    up = 0;
                    down = 0;
                    left = 0;
                    right = 0;
                    break;
            }

            if (report->TPad) {
                if (!report->nFinger1Active) {
                    if (report->Finger1X < 960)
                        report->Create = 1;
                    else
                        report->Option = 1;
                }

                if (!report->nFinger2Active) {
                    if (report->Finger2X < 960)
                        report->Create = 1;
                    else
                        report->Option = 1;
                }
            }

            ds34pad[pad].data[0] = ~(report->Create | report->L3 << 1 | report->R3 << 2 | report->Option << 3 | up << 4 | right << 5 | down << 6 | left << 7);
            ds34pad[pad].data[1] = ~(report->L2 | report->R2 << 1 | report->L1 << 2 | report->R1 << 3 | report->Triangle << 4 | report->Circle << 5 | report->Cross << 6 | report->Square << 7);

            ds34pad[pad].data[2] = report->RightStickX; // rx
            ds34pad[pad].data[3] = report->RightStickY; // ry
            ds34pad[pad].data[4] = report->LeftStickX;  // lx
            ds34pad[pad].data[5] = report->LeftStickY;  // ly

            ds34pad[pad].data[6] = right * 255; // right
            ds34pad[pad].data[7] = left * 255;  // left
            ds34pad[pad].data[8] = up * 255;    // up
            ds34pad[pad].data[9] = down * 255;  // down

            ds34pad[pad].data[10] = report->Triangle * 255; // triangle
            ds34pad[pad].data[11] = report->Circle * 255;   // circle
            ds34pad[pad].data[12] = report->Cross * 255;    // cross
            ds34pad[pad].data[13] = report->Square * 255;   // square

            ds34pad[pad].data[14] = report->L1 * 255;   // L1
            ds34pad[pad].data[15] = report->R1 * 255;   // R1
            ds34pad[pad].data[16] = report->PressureL2; // L2
            ds34pad[pad].data[17] = report->PressureR2; // R2

            // FIXED: Properly extract 4-bit battery and power fields
            battery_level = report->Battery & 0x0F; // Battery is 4 bits (0-15)
            power_state = report->Power & 0x0F;     // Power is 4 bits (0-15)

            if (report->PSButton) { // display battery level
                // Scale 4-bit battery (0-15) to 8-bit (0-255)
                ds34pad[pad].oldled[0] = (battery_level * 255) / 15;
                ds34pad[pad].oldled[1] = 0;
                ds34pad[pad].oldled[2] = 0;
            } else {
                ds34pad[pad].oldled[0] = rgbled_patterns[pad][1][0];
                ds34pad[pad].oldled[1] = rgbled_patterns[pad][1][1];
                ds34pad[pad].oldled[2] = rgbled_patterns[pad][1][2];
            }

            // FIXED: Proper power state check for DS5 (0xB is charging on DS4, DS5 uses different encoding)
            // For DS5: Power 0x0-0xA = discharging, 0xB = charging
            if ((power_state == 0xB) || (power_state == 0xA && report->Usb_plugged))
                ds34pad[pad].oldled[3] = 1;
            else
                ds34pad[pad].oldled[3] = 0;
        }
#endif
    }
}

static int LEDRumble(u8 *led, u8 lrum, u8 rrum, int pad)
{
    int ret = 0;

    PollSema(ds34pad[pad].cmd_sema);

    mips_memset(usb_buf, 0, sizeof(usb_buf));

    if (ds34pad[pad].type == DS3) {
        mips_memcpy(usb_buf, output_01_report, sizeof(output_01_report));

        usb_buf[1] = 0xFE; // rt
        usb_buf[2] = rrum; // rp
        usb_buf[3] = 0xFE; // lt
        usb_buf[4] = lrum; // lp

        usb_buf[9] = led[0] & 0x7F; // LED Conf

        if (led[3]) { // means charging, so blink
            usb_buf[13] = 0x32;
            usb_buf[18] = 0x32;
            usb_buf[23] = 0x32;
            usb_buf[28] = 0x32;
        }

        ret = UsbControlTransfer(ds34pad[pad].controlEndp, REQ_USB_OUT, USB_REQ_SET_REPORT, (HID_USB_SET_REPORT_OUTPUT << 8) | 0x01, 0, sizeof(output_01_report), usb_buf, usb_cmd_cb, (void *)pad);
    } else if (ds34pad[pad].type == DS4) {
        usb_buf[0] = 0x05;
        // Linux sends 0x03 (rumble + lightbar); blink (0x04) only while charging. Original start-up: 0xFF.
        usb_buf[1] = ds4_clone_init ? (led[3] ? 0x07 : 0x03) : 0xFF;

        usb_buf[4] = rrum; // ds4 has full control
        usb_buf[5] = lrum;

        usb_buf[6] = led[0]; // r
        usb_buf[7] = led[1]; // g
        usb_buf[8] = led[2]; // b

        if (led[3]) {           // means charging, so blink
            usb_buf[9] = 0x80;  // Time to flash bright (255 = 2.5 seconds)
            usb_buf[10] = 0x80; // Time to flash dark (255 = 2.5 seconds)
        }

        ret = UsbInterruptTransfer(ds34pad[pad].outEndp, usb_buf, 32, usb_cmd_cb, (void *)pad);
#ifdef DS5_ENABLE
    } else if (ds34pad[pad].type == DS5) {
        usb_buf[0] = 0x02; // ReportID
        usb_buf[1] = 0x03; // EnableRumbleEmulation & RumbleUseRumbleNotHaptics
        usb_buf[2] = 0x17;

        usb_buf[3] = rrum; // light weight (right motor)
        usb_buf[4] = lrum; // heavy weight (left motor)

        usb_buf[39] = 0x07; // AllowLightBrightnessChange & AllowColorLightFadeAnimation & EnableImprovedRumbleEmulation
        usb_buf[42] = 0x80; // LightFadeAnimation
        usb_buf[43] = 0xFF; // LightBrightness (max brightness)
        usb_buf[44] = 0x04; // PlayerLight (player 1)

        usb_buf[45] = led[0]; // r
        usb_buf[46] = led[1]; // g
        usb_buf[47] = led[2]; // b

        ret = UsbInterruptTransfer(ds34pad[pad].outEndp, usb_buf, 48, usb_cmd_cb, (void *)pad);
#endif
    }

    ds34pad[pad].oldled[0] = led[0];
    ds34pad[pad].oldled[1] = led[1];
    ds34pad[pad].oldled[2] = led[2];
    ds34pad[pad].oldled[3] = led[3];

    ds34pad[pad].lrum = lrum;
    ds34pad[pad].rrum = rrum;

    return ret;
}

static unsigned int timeout(void *arg)
{
    int sema = (int)arg;
    iSignalSema(sema);
    return 0;
}

static void TransferWait(int sema)
{
    iop_sys_clock_t cmd_timeout;

    cmd_timeout.lo = 200000;
    cmd_timeout.hi = 0;

    if (SetAlarm(&cmd_timeout, timeout, (void *)sema) == 0) {
        WaitSema(sema);
        CancelAlarm(timeout, (void *)sema);
    }
}

static int LEDRUM(u8 *led, u8 lrum, u8 rrum, int pad)
{
    int ret = 0;

    WaitSema(ds34pad[pad].sema);

    if (ds34pad[pad].type == SHANWAN || usb_is_event_pad(pad)) {
        // SHANWAN has no motors. GIP and XInput send the levels at once without waiting (a stop on unload must not
        // depend on another input poll); a transfer still in flight sends them when it completes.
        ds34pad[pad].lrum = lrum;
        ds34pad[pad].rrum = rrum;
        if (usb_is_event_pad(pad))
            gip_send_rumble(pad, lrum, rrum);
    } else if (ds34pad[pad].update_rum) {
        ret = LEDRumble(led, lrum, rrum, pad);

        if (ret == USB_RC_OK)
            TransferWait(ds34pad[pad].cmd_sema);
        else
            DPRINTF("DS34USB: LEDRUM usb transfer error 0x%02X\n", ret);
    }

    SignalSema(ds34pad[pad].sema);

    return ret;
}

static int LED(u8 *led, int pad)
{
    return LEDRUM(led, ds34pad[pad].lrum, ds34pad[pad].rrum, pad);
}

static int Rumble(u8 lrum, u8 rrum, int pad)
{
    return LEDRUM(ds34pad[pad].oldled, lrum, rrum, pad);
}

void ds34usb_set_rumble(u8 lrum, u8 rrum, int port)
{
    if (port >= MAX_PADS)
        return;

    Rumble(lrum, rrum, port);
}

void ds34usb_set_led(u8 *led, int port)
{
    if (port >= MAX_PADS)
        return;

    LED(led, port);
}

void ds34usb_get_data(char *dst, int size, int port)
{
    int ret;

    if (port >= MAX_PADS)
        return;

    WaitSema(ds34pad[port].sema);

    if (usb_is_event_pad(port)) {
        // Queue the next read and serve the latest state without waiting on USB. Mask interrupts
        // around the copy: gip_in_cb publishes ds2 from USBD callback context (see gip_in_cb).
        int state;
        gip_arm(port);
        gip_send_rumble(port, ds34pad[port].lrum, ds34pad[port].rrum);
        CpuSuspendIntr(&state);
        mips_memcpy(dst, ds34pad[port].data, size);
        CpuResumeIntr(state);
        SignalSema(ds34pad[port].sema);
        return;
    }

    PollSema(ds34pad[port].sema);

    ret = UsbInterruptTransfer(ds34pad[port].interruptEndp, usb_buf, MAX_BUFFER_SIZE, usb_data_cb, (void *)port);

    if (ret == USB_RC_OK) {
        TransferWait(ds34pad[port].sema);
        if (!usb_resulCode)
            readReport(usb_buf, port);

        usb_resulCode = 1;
    } else {
        DPRINTF("DS34USB: ds34usb_get_data usb transfer error %d\n", ret);
    }

    mips_memcpy(dst, ds34pad[port].data, size);

    SignalSema(ds34pad[port].sema);
}

int ds34usb_get_bdaddr(u8 *data, int port)
{
    int i, ret;

    if (port >= MAX_PADS)
        return 0;

    if (ds34pad[port].type == SHANWAN || usb_is_event_pad(port)) // not a Bluetooth pad: no pairing address to read
        return 0;

    if (ds34pad[port].update_rum) {
        ds34pad[port].update_rum = 0;
        return 0;
    }

    WaitSema(ds34pad[port].sema);

    PollSema(ds34pad[port].cmd_sema);

    if (ds34pad[port].type == DS3) {
        ret = UsbControlTransfer(ds34pad[port].controlEndp, REQ_USB_IN, USB_REQ_GET_REPORT, (HID_USB_GET_REPORT_FEATURE << 8) | 0xF5, 0, 8, usb_buf, usb_cmd_cb, (void *)port);

        if (ret == USB_RC_OK) {
            TransferWait(ds34pad[port].cmd_sema);

            for (i = 0; i < 6; i++)
                data[5 - i] = usb_buf[2 + i];

            ret = 1;
        } else {
            DPRINTF("DS34USB: ds3usb_get_bdaddr usb transfer error %d\n", ret);
            ret = 0;
        }
    }
#ifdef DS5_ENABLE
    else if (ds34pad[port].type == DS5) {
        ret = UsbControlTransfer(ds34pad[port].controlEndp, REQ_USB_IN, USB_REQ_GET_REPORT, (HID_USB_GET_REPORT_FEATURE << 8) | 0x09, 0, 8, usb_buf, usb_cmd_cb, (void *)port);

        if (ret == USB_RC_OK) {
            TransferWait(ds34pad[port].cmd_sema);

            for (i = 0; i < 6; i++)
                data[5 - i] = usb_buf[2 + i];

            ret = 1;
        } else {
            DPRINTF("DS34USB: ds5usb_get_bdaddr usb transfer error %d\n", ret);
            ret = 0;
        }
    }
#endif
    else {
        ret = UsbControlTransfer(ds34pad[port].controlEndp, REQ_USB_IN, USB_REQ_GET_REPORT, (HID_USB_GET_REPORT_FEATURE << 8) | 0x12, 0, 16, usb_buf, usb_cmd_cb, (void *)port);

        if (ret == USB_RC_OK) {
            TransferWait(ds34pad[port].cmd_sema);

            for (i = 0; i < 6; i++)
                data[5 - i] = usb_buf[15 - i];

            ret = 1;
        } else {
            DPRINTF("DS34USB: ds3usb_get_bdaddr usb transfer error %d\n", ret);
            ret = 0;
        }
    }

    ds34pad[port].update_rum = 1;
    SignalSema(ds34pad[port].sema);

    return ret;
}

void ds34usb_set_bdaddr(u8 *data, int port)
{
    int i, ret;

    if (port >= MAX_PADS || ds34pad[port].type == SHANWAN || usb_is_event_pad(port)) // not a Bluetooth pad: nothing to pair
        return;

    WaitSema(ds34pad[port].sema);

    PollSema(ds34pad[port].cmd_sema);

    if (ds34pad[port].type == DS3) {
        usb_buf[0] = 0x01;
        usb_buf[1] = 0x00;

        for (i = 0; i < 6; i++)
            usb_buf[i + 2] = data[5 - i];

        ret = UsbControlTransfer(ds34pad[port].controlEndp, REQ_USB_OUT, USB_REQ_SET_REPORT, (HID_USB_GET_REPORT_FEATURE << 8) | 0xF5, 0, 8, usb_buf, usb_cmd_cb, (void *)port);
    } else {
        usb_buf[0] = 0x13;

        for (i = 0; i < 6; i++)
            usb_buf[i + 1] = data[i];

        for (i = 0; i < sizeof(link_key); i++)
            usb_buf[i + 7] = link_key[i];

        ret = UsbControlTransfer(ds34pad[port].controlEndp, REQ_USB_OUT, USB_REQ_SET_REPORT, (HID_USB_GET_REPORT_FEATURE << 8) | 0x13, 0, 24, usb_buf, usb_cmd_cb, (void *)port);
    }

    if (ret == USB_RC_OK)
        TransferWait(ds34pad[port].cmd_sema);
    else
        DPRINTF("DS34USB: ds3usb_set_bdaddr usb transfer error %d\n", ret);

    SignalSema(ds34pad[port].sema);
}

void ds34usb_reset()
{
    int pad;

    for (pad = 0; pad < MAX_PADS; pad++)
        usb_release(pad);
}

int ds34usb_get_status(int port)
{
    int ret;

    if (port >= MAX_PADS)
        return 0;

    WaitSema(ds34pad[port].sema);
    ret = ds34pad[port].status;
    SignalSema(ds34pad[port].sema);

    return ret;
}

void ds34usb_init(u8 pads)
{
    u8 pad;

    for (pad = 0; pad < MAX_PADS; pad++) {
        WaitSema(ds34pad[pad].sema);
        ds34pad[pad].enabled = (pads >> pad) & 1;
        SignalSema(ds34pad[pad].sema);
    }
}

// Options sent by the EE (ds34usb_set_options in libds34usb): bit 0 = DS4 clone start-up. Switched off, it counts
// from a pad's next connection.
void ds34usb_set_options(u8 options)
{
    int pad, waiting, state;

    ds4_clone_init = options & 1;
    for (pad = 0; ds4_clone_init && pad < MAX_PADS; pad++) {
        void *arg = gip_callback_arg(pad); // taken first: the start-up stops by itself if the pad is released after this
        CpuSuspendIntr(&state);            // one look: usb_config_set may start the same pad at any moment
        waiting = ds34pad[pad].type == DS4 && ds4_init_stage[pad] == 0 && (ds34pad[pad].status & DS34USB_STATE_CONFIGURED);
        CpuResumeIntr(state);
        if (waiting) // a clone that connected under the original start-up never streams: start it now
            ds4_init_step(pad, arg);
    }
}

static void rpc_thread(void *data);
static void *rpc_sf(int cmd, void *data, int size);

static SifRpcDataQueue_t rpc_que __attribute__((aligned(16)));
static SifRpcServerData_t rpc_svr __attribute__((aligned(16)));

static int rpc_buf[64] __attribute((aligned(16)));

#define DS34USB_INIT       1
#define DS34USB_GET_STATUS 2
#define DS34USB_GET_BDADDR 3
#define DS34USB_SET_BDADDR 4
#define DS34USB_SET_RUMBLE 5
#define DS34USB_SET_LED    6
#define DS34USB_GET_DATA   7
#define DS34USB_RESET      8
#define DS34USB_OPTIONS    9

#define DS34USB_BIND_RPC_ID 0x18E3878E

void rpc_thread(void *data)
{
    SifInitRpc(0);
    SifSetRpcQueue(&rpc_que, GetThreadId());
    SifRegisterRpc(&rpc_svr, DS34USB_BIND_RPC_ID, rpc_sf, rpc_buf, NULL, NULL, &rpc_que);
    SifRpcLoop(&rpc_que);
}

void *rpc_sf(int cmd, void *data, int size)
{
    switch (cmd) {
        case DS34USB_INIT:
            ds34usb_init(*(u8 *)data);
            break;
        case DS34USB_GET_STATUS:
            *(u8 *)data = ds34usb_get_status(*(u8 *)data);
            break;
        case DS34USB_GET_BDADDR:
            *(u8 *)data = ds34usb_get_bdaddr(((u8 *)data + 1), *(u8 *)data);
            break;
        case DS34USB_SET_BDADDR:
            ds34usb_set_bdaddr(((u8 *)data + 1), *(u8 *)data);
            break;
        case DS34USB_SET_RUMBLE:
            ds34usb_set_rumble(*((u8 *)data + 1), *((u8 *)data + 2), *(u8 *)data);
            break;
        case DS34USB_SET_LED:
            ds34usb_set_led(((u8 *)data + 1), *(u8 *)data);
            break;
        case DS34USB_GET_DATA:
            ds34usb_get_data((char *)data, 18, *(u8 *)data);
            break;
        case DS34USB_OPTIONS:
            ds34usb_set_options(*(u8 *)data);
            break;
        case DS34USB_RESET:
            ds34usb_reset();
            break;
        default:
            break;
    }

    return data;
}

int _start(int argc, char *argv[])
{
    int pad;
    u8 enable = 0xFF;

    if (argc > 1) {
        enable = argv[1][0];
    }

    for (pad = 0; pad < MAX_PADS; pad++) {
        ds34pad[pad].status = 0;
        ds34pad[pad].devId = -1;
        ds34pad[pad].oldled[0] = 0;
        ds34pad[pad].oldled[1] = 0;
        ds34pad[pad].oldled[2] = 0;
        ds34pad[pad].oldled[3] = 0;
        ds34pad[pad].lrum = 0;
        ds34pad[pad].rrum = 0;
        ds34pad[pad].update_rum = 1;
        ds34pad[pad].sema = -1;
        ds34pad[pad].cmd_sema = -1;
        ds34pad[pad].controlEndp = -1;
        ds34pad[pad].interruptEndp = -1;
        ds34pad[pad].outEndp = -1;
        ds34pad[pad].enabled = (enable >> pad) & 1;
        ds34pad[pad].type = 0;

        ds34pad[pad].data[0] = 0xFF;
        ds34pad[pad].data[1] = 0xFF;

        mips_memset(&ds34pad[pad].data[2], 0x7F, 4);
        mips_memset(&ds34pad[pad].data[6], 0x00, 12);

        ds34pad[pad].sema = CreateMutex(IOP_MUTEX_UNLOCKED);
        ds34pad[pad].cmd_sema = CreateMutex(IOP_MUTEX_UNLOCKED);

        if (ds34pad[pad].sema < 0 || ds34pad[pad].cmd_sema < 0) {
            DPRINTF("DS34USB: Failed to allocate I/O semaphore.\n");
            return MODULE_NO_RESIDENT_END;
        }
    }

    if (UsbRegisterDriver(&usb_driver) != USB_RC_OK) {
        DPRINTF("DS34USB: Error registering USB devices\n");
        return MODULE_NO_RESIDENT_END;
    }

    iop_thread_t rpc_th;

    rpc_th.attr = TH_C;
    rpc_th.thread = rpc_thread;
    rpc_th.priority = 40;
    rpc_th.stacksize = 0x800;
    rpc_th.option = 0;

    int thid = CreateThread(&rpc_th);

    if (thid > 0) {
        StartThread(thid, NULL);
        return MODULE_RESIDENT_END;
    }

    return MODULE_NO_RESIDENT_END;
}
