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
#include "sys_utils.h"
#include "padmacro.h"

// #define DPRINTF(x...) printf(x)
#define DPRINTF(x...)

#define REQ_USB_OUT (USB_DIR_OUT | USB_TYPE_CLASS | USB_RECIP_INTERFACE)
#define REQ_USB_IN  (USB_DIR_IN | USB_TYPE_CLASS | USB_RECIP_INTERFACE)

#define MAX_PADS 4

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
        {{0x00, 0x10, 0x00}, {0x00, 0x7F, 0x00}}, // light green/green
        {{0x10, 0x10, 0x00}, {0x7F, 0x7F, 0x00}}, // light yellow/yellow
        {{0x00, 0x10, 0x10}, {0x00, 0x7F, 0x7F}}, // light cyan/cyan
};

static u8 usb_buf[MAX_BUFFER_SIZE + 32] __attribute((aligned(4))) = {0};
static u8 data_buf[MAX_PADS][MAX_BUFFER_SIZE + 32] __attribute((aligned(4)));

// GIP pads: the power-on packet an Xbox One pad needs before it reports, and a per-pad read buffer.
static u8 gip_power_on[] __attribute((aligned(64))) = {GIP_CMD_POWER, GIP_OPT_INTERNAL, 0x00, 0x01, 0x00};
// Xbox One S pads (045e:02ea, 045e:0b00) need this follow-up packet after the power-on one (xpad.c).
static u8 gip_s_init[] __attribute((aligned(64))) = {GIP_CMD_POWER, GIP_OPT_INTERNAL, 0x00, 0x0f, 0x06};
static u8 gip_buf[MAX_PADS][MAX_BUFFER_SIZE] __attribute((aligned(64)));
// Latest translated-but-not-macro'd report per pad. A GIP pad reports only when its state changes,
// so the macro layer must run on each poll (see ds34usb_get_data), not once in gip_in_cb: otherwise
// a held autofire/turbo macro never advances while the pad sends nothing.
static struct ds2report gip_ds2_raw[MAX_PADS];
// Rumble state, per pad (see gip_send_rumble). Declared here so usb_release() can reset it.
static u8 gip_rumble_buf[MAX_PADS][16] __attribute__((aligned(64)));
static u8 gip_rumble_last[MAX_PADS][2];
static volatile u8 gip_rumble_inflight[MAX_PADS];
static u8 gip_rumble_seq[MAX_PADS];

int usb_probe(int devId);
int usb_connect(int devId);
int usb_disconnect(int devId);

static void usb_release(int pad);
static void usb_config_set(int result, int count, void *arg);
static void gip_arm(int pad);

UsbDriver usb_driver = {NULL, NULL, "ds34usb", usb_probe, usb_connect, usb_disconnect};

static void DS3USB_init(int pad);
static void readReport(u8 *data, int pad);
static int LEDRumble(u8 *led, u8 lrum, u8 rrum, int pad);

ds34usb_device ds34pad[MAX_PADS];

// A GIP pad carries class 0xFF, subclass 0x47, protocol 0xD0 on its first interface.
static int usb_is_gip(const UsbInterfaceDescriptor *interface)
{
    return interface != NULL &&
           interface->bInterfaceClass == GIP_INTF_CLASS &&
           interface->bInterfaceSubClass == GIP_INTF_SUBCLASS &&
           interface->bInterfaceProtocol == GIP_INTF_PROTOCOL;
}

// Find the first interface descriptor inside a configuration. A composite device can place an
// Interface Association Descriptor (or other class-specific descriptors) before the first
// interface, so (char *)config + config->bLength is not always the interface -- walk by bLength
// until a USB_DT_INTERFACE is reached, and stop on a zero bLength to avoid an endless loop.
static UsbInterfaceDescriptor *ds34_find_interface(UsbConfigDescriptor *config)
{
    char *p, *end;

    if (config == NULL || config->bLength == 0)
        return NULL;

    p = (char *)config + config->bLength;
    end = (char *)config + config->wTotalLength;
    // bLength and bDescriptorType share offsets 0 and 1 in every descriptor, so any descriptor
    // pointer reads them. +2 ensures both bytes are inside the buffer before dereferencing.
    while (p + 2 <= end) {
        UsbInterfaceDescriptor *h = (UsbInterfaceDescriptor *)p;
        if (h->bLength == 0)
            return NULL;
        if (h->bDescriptorType == USB_DT_INTERFACE) {
            // Only accept the interface if its whole descriptor fits inside the configuration:
            // usb_is_gip reads bInterfaceClass/SubClass/Protocol, so a header that stops short of
            // wTotalLength would read class/subclass/protocol past the buffer.
            if (p + sizeof(UsbInterfaceDescriptor) > end)
                return NULL;
            return h;
        }
        p += h->bLength;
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
    if (gip_config != NULL && usb_is_gip(ds34_find_interface(gip_config)))
        return 1;

    if (device->idVendor == SONY_VID && (device->idProduct == GUITAR_HERO_PS3_PID || device->idProduct == ROCK_BAND_PS3_PID)) {
        return 1;
    }

    if (device->idVendor == DS34_VID && (device->idProduct == DS3_PID || device->idProduct == DS4_PID || device->idProduct == DS4_PID_SLIM))
        return 1;

    if (device->idVendor == SHANWAN_VID && device->idProduct == SHANWAN_PS3_PID)
        return 1;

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
        ds34pad[pad].type = GIP;   // checked first: a GIP pad has no DS3/DS4 PID
        ds34pad[pad].outEndp = -1; // ds34usb_init() does not reset it, and the power-on packet needs it
        epCount = interface->bNumEndpoints - 1;
    } else if (device->idVendor == SHANWAN_VID && device->idProduct == SHANWAN_PS3_PID) {
        ds34pad[pad].type = SHANWAN; // checked first: its PID would otherwise fall through to DS4
        epCount = interface->bNumEndpoints - 1;
    } else if (device->idProduct == DS3_PID) {
        ds34pad[pad].type = DS3;
        epCount = interface->bNumEndpoints - 1;
    } else if (device->idProduct == GUITAR_HERO_PS3_PID) {
        ds34pad[pad].type = GUITAR_GH;
        epCount = interface->bNumEndpoints - 1;
    } else if (device->idProduct == ROCK_BAND_PS3_PID) {
        ds34pad[pad].type = GUITAR_RB;
        epCount = interface->bNumEndpoints - 1;
    } else {
        ds34pad[pad].type = DS4;
        epCount = 20; // ds4 v2 returns interface->bNumEndpoints as 0
    }

    // An interface that reports no endpoints would leave epCount at -1, and the walk below would
    // then run past the descriptors. Branches that set a fixed count are not affected.
    if (epCount < 0) {
        usb_release(pad);
        return 1;
    }

    endpoint = (UsbEndpointDescriptor *)UsbGetDeviceStaticDescriptor(devId, NULL, USB_DT_ENDPOINT);

    do {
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

        endpoint = (UsbEndpointDescriptor *)((char *)endpoint + endpoint->bLength);

    } while (epCount--);

    // ShanWan is input-only, so it needs only its input endpoint.
    if (ds34pad[pad].interruptEndp < 0 || (ds34pad[pad].outEndp < 0 && ds34pad[pad].type != SHANWAN)) {
        usb_release(pad);
        return 1;
    }

    ds34pad[pad].status |= DS34USB_STATE_CONNECTED;

    if (UsbSetDeviceConfiguration(ds34pad[pad].controlEndp, config->bConfigurationValue, usb_config_set, (void *)pad) != USB_RC_OK) {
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

    if (ds34pad[pad].interruptEndp >= 0)
        UsbCloseEndpoint(ds34pad[pad].interruptEndp);

    if (ds34pad[pad].outEndp >= 0)
        UsbCloseEndpoint(ds34pad[pad].outEndp);

    ds34pad[pad].controlEndp = -1;
    ds34pad[pad].interruptEndp = -1;
    ds34pad[pad].outEndp = -1;
    ds34pad[pad].devId = -1;
    ds34pad[pad].status = DS34USB_STATE_DISCONNECTED;
    ds34pad[pad].data_pending = 0;
    gip_rumble_inflight[pad] = 0;
    gip_rumble_last[pad][0] = 0xFF; // force a resend after a reconnect
    gip_rumble_last[pad][1] = 0xFF;
    PollSema(ds34pad[pad].data_sema); // drop a completion left from this connection

    SignalSema(ds34pad[pad].sema);
}

static void usb_data_cb(int resultCode, int bytes, void *arg)
{
    int pad = (int)arg;

    // DPRINTF("DS34USB: usb_data_cb: res %d, bytes %d, arg %p \n", resultCode, bytes, arg);

    ds34pad[pad].data_result = resultCode;
    ds34pad[pad].data_pending = 0;

    SignalSema(ds34pad[pad].data_sema);
}

static void usb_cmd_cb(int resultCode, int bytes, void *arg)
{
    int pad = (int)arg;

    // DPRINTF("DS34USB: usb_cmd_cb: res %d, bytes %d, arg %p \n", resultCode, bytes, arg);

    SignalSema(ds34pad[pad].cmd_sema);
}

static void gip_out_cb(int resultCode, int bytes, void *arg)
{
    // The power-on packet passes arg == NULL; a rumble transfer passes (pad + 1) so it can clear
    // the in-flight flag. On error, invalidate the cached last-sent state so the next poll resends.
    if (arg != NULL) {
        int pad = (int)arg - 1;
        if (pad >= 0 && pad < MAX_PADS) {
            gip_rumble_inflight[pad] = 0;
            if (resultCode != USB_RC_OK) {
                gip_rumble_last[pad][0] = 0xFF;
                gip_rumble_last[pad][1] = 0xFF;
            }
        }
    }
}

// A GIP pad reports on its own schedule, and only when its state changes. The game polls the pad
// a few times per frame, so one read is queued per poll (see ds34usb_get_data) and the completion
// only parses the report. Re-queueing here would cost an IOP interrupt for every report the pad
// sends, which competes with the USB disc image the game is streaming.
static void gip_in_cb(int resultCode, int bytes, void *arg)
{
    int pad = (int)arg;
    struct ds2report snapshot;
    int state;

    ds34pad[pad].data_pending = 0;

    // Other packets (announce, virtual key, firmware) carry no pad state and are skipped.
    if (resultCode == USB_RC_OK && bytes >= GIP_INPUT_LEN && gip_buf[pad][0] == GIP_CMD_INPUT) {
        // Store the raw translated report under an interrupt mask: this runs in USBD callback context
        // while ds34usb_get_data() reads gip_ds2_raw[pad], so a field-by-field write here could hand
        // the reader a torn 18-byte frame. The macro layer runs per poll in ds34usb_get_data(), not
        // here: the pad reports only on state change, so running it once would freeze held macros.
        translate_pad_gip(gip_buf[pad], &snapshot);
        CpuSuspendIntr(&state);
        mips_memcpy(&gip_ds2_raw[pad], &snapshot, sizeof(snapshot));
        CpuResumeIntr(state);
    }
}

// Vibration for a GIP pad: GIP_CMD_RUMBLE 0x09, nine payload bytes, motors 0x0F, strong motor at
// payload byte 4 and weak at byte 5 (as xpad.c). Sent only when the values change.
// Per-pad buffer and in-flight flag (declared near the top): a single shared buffer would be
// overwritten by a second pad (or a rapid update) while USBD is still transmitting it.
static void gip_send_rumble(int pad, u8 strong, u8 weak)
{
    int ret;
    u8 weak_amp;

    if (ds34pad[pad].type != GIP || ds34pad[pad].outEndp < 0 || !(ds34pad[pad].status & DS34USB_STATE_RUNNING))
        return;
    // weak is the DS2 small-motor 1-bit flag (0/1, like the DS4 branch's usb_buf[4] = rrum * 255);
    // expand it to a GIP amplitude so the pad actually buzzes instead of barely twitching.
    weak_amp = weak ? 0xFF : 0;
    if (gip_rumble_last[pad][0] == strong && gip_rumble_last[pad][1] == weak_amp)
        return;
    if (gip_rumble_inflight[pad]) // a prior transfer still owns the buffer
        return;

    for (int i = 0; i < 16; i++)
        gip_rumble_buf[pad][i] = 0;
    gip_rumble_buf[pad][0] = 0x09;                  /* GIP_CMD_RUMBLE */
    gip_rumble_buf[pad][2] = gip_rumble_seq[pad]++; /* sequence: firmware drops repeated numbers */
    gip_rumble_buf[pad][3] = 0x09;                  /* payload length */
    gip_rumble_buf[pad][5] = 0x0F;                  /* all motors */
    gip_rumble_buf[pad][8] = strong;
    gip_rumble_buf[pad][9] = weak_amp;
    gip_rumble_buf[pad][10] = 0xFF;                               /* on-duration */
    gip_rumble_buf[pad][12] = (strong || weak_amp) ? 0xEB : 0x00; /* repeat: sustain until next packet */

    gip_rumble_inflight[pad] = 1;
    ret = UsbInterruptTransfer(ds34pad[pad].outEndp, gip_rumble_buf[pad], 13, gip_out_cb, (void *)(pad + 1));
    if (ret != USB_RC_OK) {
        gip_rumble_inflight[pad] = 0;
        return;
    }
    gip_rumble_last[pad][0] = strong;
    gip_rumble_last[pad][1] = weak_amp;
}

static void gip_arm(int pad)
{
    if (ds34pad[pad].data_pending || ds34pad[pad].interruptEndp < 0 || !(ds34pad[pad].status & DS34USB_STATE_RUNNING))
        return;

    ds34pad[pad].data_pending = 1;
    if (UsbInterruptTransfer(ds34pad[pad].interruptEndp, gip_buf[pad], MAX_BUFFER_SIZE, gip_in_cb, (void *)pad) != USB_RC_OK)
        ds34pad[pad].data_pending = 0;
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
        // An Xbox One pad stays silent until it gets the power-on packet. No LED or rumble reports:
        // the pad does not use the DS3/DS4 ones.
        u8 zero[GIP_INPUT_LEN];
        int i;
        for (i = 0; i < GIP_INPUT_LEN; i++)
            zero[i] = 0;
        // Neutral until the first report arrives, and the same neutral state for the per-poll macro source.
        translate_pad_gip(zero, &ds34pad[pad].ds2);
        mips_memcpy(&gip_ds2_raw[pad], &ds34pad[pad].ds2, sizeof(gip_ds2_raw[pad]));

        if (UsbInterruptTransfer(ds34pad[pad].outEndp, gip_power_on, sizeof(gip_power_on), gip_out_cb, NULL) != USB_RC_OK) {
            SignalSema(ds34pad[pad].sema);
            usb_release(pad);
            return;
        }
        // Xbox One S pads need a second init packet (xpad.c). Treat its failure like the power-on
        // one: without it the pad stays silent, so free the slot rather than leave it half-initialised.
        if (ds34pad[pad].vid == 0x045e && (ds34pad[pad].pid == 0x02ea || ds34pad[pad].pid == 0x0b00)) {
            if (UsbInterruptTransfer(ds34pad[pad].outEndp, gip_s_init, sizeof(gip_s_init), gip_out_cb, NULL) != USB_RC_OK) {
                SignalSema(ds34pad[pad].sema);
                usb_release(pad);
                return;
            }
        }

        ds34pad[pad].analog_btn = 1; // no PS button to switch modes, so start in analog mode
        ds34pad[pad].status |= DS34USB_STATE_RUNNING;
        SignalSema(ds34pad[pad].sema);
        gip_arm(pad);
        return;
    }

    if (ds34pad[pad].type == SHANWAN) {
        // It answers neither the DS3 enable report nor the LED/rumble report, and sending them can
        // stall the bus for the USB storage that shares it (freergam3r). It reports without them.
        ds34pad[pad].status |= DS34USB_STATE_RUNNING;
        SignalSema(ds34pad[pad].sema);
        return;
    }

    if (ds34pad[pad].type == DS3) {
        DS3USB_init(pad);
        DelayThread(10000);
        led[0] = led_patterns[pad][1];
        led[3] = 0;
    } else if (ds34pad[pad].type == DS4) {
        led[0] = rgbled_patterns[pad][1][0];
        led[1] = rgbled_patterns[pad][1][1];
        led[2] = rgbled_patterns[pad][1][2];
        led[3] = 0;
    }

    LEDRumble(led, 0, 0, pad);

    ds34pad[pad].status |= DS34USB_STATE_RUNNING;

    SignalSema(ds34pad[pad].sema);
}

// Own buffer: nothing waits for this transfer, and LEDRumble() rewrites usb_buf right after it.
static u8 ds3_enable_report[] __attribute((aligned(4))) = {0x42, 0x0c, 0x00, 0x00};

static void DS3USB_init(int pad)
{
    UsbControlTransfer(ds34pad[pad].controlEndp, REQ_USB_OUT, USB_REQ_SET_REPORT, (HID_USB_GET_REPORT_FEATURE << 8) | 0xF4, 0, 4, ds3_enable_report, NULL, NULL);
}

#define MAX_DELAY 10

static void readReport(u8 *data, int pad_idx)
{
    ds34usb_device *pad = &ds34pad[pad_idx];
    // GIP pads are parsed in gip_in_cb (under an interrupt mask), not here.
    if (pad->type == GUITAR_GH || pad->type == GUITAR_RB) {
        struct ds3guitarreport *report;

        report = (struct ds3guitarreport *)data;

        translate_pad_guitar(report, &pad->ds2, pad->type == GUITAR_GH);
        padMacroPerform(&pad->ds2, report->PSButton);
    }
    if (pad->type == SHANWAN) { // no report ID: data[0] is a button byte and can be 0
        translate_pad_shanwan(data, &pad->ds2);
        padMacroPerform(&pad->ds2, 0); // The tested unit reports ANALOG as a mode button; no PS/Home input is established for it
        return;
    }
    if (data[0]) {

        if (pad->type == DS3) {
            struct ds3report *report;

            report = (struct ds3report *)&data[2];

            if (report->RightStickX == 0 && report->RightStickY == 0) // ledrumble cmd causes null report sometime
                return;

            pad->data[0] = ~report->ButtonStateL;
            pad->data[1] = ~report->ButtonStateH;

            translate_pad_ds3(report, &pad->ds2, 0);
            padMacroPerform(&pad->ds2, report->PSButton);
            if (report->PSButton) {                                    // display battery level
                if (report->Select && (pad->btn_delay == MAX_DELAY)) { // PS + SELECT
                    if (pad->analog_btn < 2)                           // unlocked mode
                        pad->analog_btn = !pad->analog_btn;

                    pad->oldled[0] = led_patterns[pad_idx][(pad->analog_btn & 1)];
                    pad->btn_delay = 1;
                } else {
                    if (report->Power <= 0x05)
                        pad->oldled[0] = power_level[report->Power];

                    if (pad->btn_delay < MAX_DELAY)
                        pad->btn_delay++;
                }
            } else {
                pad->oldled[0] = led_patterns[pad_idx][(pad->analog_btn & 1)];

                if (pad->btn_delay > 0)
                    pad->btn_delay--;
            }

            if (report->Power == 0xEE) // charging
                pad->oldled[3] = 1;
            else
                pad->oldled[3] = 0;

        } else if (pad->type == DS4) {
            struct ds4report *report;
            report = (struct ds4report *)data;
            translate_pad_ds4(report, &pad->ds2, 1);
            padMacroPerform(&pad->ds2, report->PSButton);

            if (report->PSButton) {                                   // display battery level
                if (report->Share && (pad->btn_delay == MAX_DELAY)) { // PS + Share
                    if (pad->analog_btn < 2)                          // unlocked mode
                        pad->analog_btn = !pad->analog_btn;

                    pad->oldled[0] = rgbled_patterns[pad_idx][(pad->analog_btn & 1)][0];
                    pad->oldled[1] = rgbled_patterns[pad_idx][(pad->analog_btn & 1)][1];
                    pad->oldled[2] = rgbled_patterns[pad_idx][(pad->analog_btn & 1)][2];
                    pad->btn_delay = 1;
                } else {
                    pad->oldled[0] = report->Battery;
                    pad->oldled[1] = 0;
                    pad->oldled[2] = 0;

                    if (pad->btn_delay < MAX_DELAY)
                        pad->btn_delay++;
                }
            } else {
                pad->oldled[0] = rgbled_patterns[pad_idx][(pad->analog_btn & 1)][0];
                pad->oldled[1] = rgbled_patterns[pad_idx][(pad->analog_btn & 1)][1];
                pad->oldled[2] = rgbled_patterns[pad_idx][(pad->analog_btn & 1)][2];

                if (pad->btn_delay > 0)
                    pad->btn_delay--;
            }

            if (report->Power != 0xB && report->Usb_plugged) // charging
                pad->oldled[3] = 1;
            else
                pad->oldled[3] = 0;
        }
        if (pad->btn_delay > 0) {
            pad->update_rum = 1;
        }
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

        if (led[3]) // means charging, so blink
        {
            usb_buf[13] = 0x32;
            usb_buf[18] = 0x32;
            usb_buf[23] = 0x32;
            usb_buf[28] = 0x32;
        }

        ret = UsbControlTransfer(ds34pad[pad].controlEndp, REQ_USB_OUT, USB_REQ_SET_REPORT, (HID_USB_SET_REPORT_OUTPUT << 8) | 0x01, 0, sizeof(output_01_report), usb_buf, usb_cmd_cb, (void *)pad);
    } else if (ds34pad[pad].type == DS4) {
        usb_buf[0] = 0x05;
        usb_buf[1] = 0xFF;

        usb_buf[4] = rrum * 255; // ds4 has full control
        usb_buf[5] = lrum;

        usb_buf[6] = led[0]; // r
        usb_buf[7] = led[1]; // g
        usb_buf[8] = led[2]; // b

        if (led[3]) // means charging, so blink
        {
            usb_buf[9] = 0x80;  // Time to flash bright (255 = 2.5 seconds)
            usb_buf[10] = 0x80; // Time to flash dark (255 = 2.5 seconds)
        }

        ret = UsbInterruptTransfer(ds34pad[pad].outEndp, usb_buf, 32, usb_cmd_cb, (void *)pad);
    }

    ds34pad[pad].oldled[0] = led[0];
    ds34pad[pad].oldled[1] = led[1];
    ds34pad[pad].oldled[2] = led[2];
    ds34pad[pad].oldled[3] = led[3];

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

void ds34usb_set_rumble(u8 lrum, u8 rrum, int port)
{
    WaitSema(ds34pad[port].sema);

    ds34pad[port].update_rum = 1;
    ds34pad[port].lrum = lrum;
    ds34pad[port].rrum = rrum;

    SignalSema(ds34pad[port].sema);
}

int ds34usb_get_data(u8 *dst, int size, int port)
{
    int ret = 0;

    WaitSema(ds34pad[port].sema);

    if (ds34pad[port].type == GIP) {
        // The read is queued per poll (see gip_in_cb); serve the latest state without waiting on USB.
        // Run the macro layer here, once per poll, on a fresh copy of the raw report: the pad reports
        // only when its state changes, so a per-poll macro (autofire/turbo) must advance on every poll
        // even while no new report arrives. Mask interrupts around the read of gip_ds2_raw[port]:
        // gip_in_cb publishes it from USBD callback context.
        int state;
        struct ds2report processed;
        gip_arm(port);
        ret = ds34pad[port].analog_btn & 1;
        gip_send_rumble(port, ds34pad[port].lrum, ds34pad[port].rrum);
        CpuSuspendIntr(&state);
        mips_memcpy(&processed, &gip_ds2_raw[port], sizeof(processed));
        CpuResumeIntr(state);
        padMacroPerform(&processed, 0); // the Guide button is a separate GIP packet and is not read
        mips_memcpy(dst, &processed, size);
        SignalSema(ds34pad[port].sema);
        return ret;
    }

    // A transfer whose wait timed out stays queued; start the next one only after it has completed.
    if (!ds34pad[port].data_pending) {
        if (PollSema(ds34pad[port].data_sema) == 0 && !ds34pad[port].data_result) // it completed late
            readReport(data_buf[port], port);

        ds34pad[port].data_pending = 1;
        ret = UsbInterruptTransfer(ds34pad[port].interruptEndp, data_buf[port], MAX_BUFFER_SIZE, usb_data_cb, (void *)port);
        if (ret != USB_RC_OK) {
            ds34pad[port].data_pending = 0;
            DPRINTF("DS34USB: ds34usb_get_data usb transfer error %d\n", ret);
        }
    }

    if (ds34pad[port].data_pending) {
        TransferWait(ds34pad[port].data_sema);
        if (!ds34pad[port].data_pending) {
            // Completed just after the timeout woke the wait: drop its signal, or the next call reads this report again.
            PollSema(ds34pad[port].data_sema);
            if (!ds34pad[port].data_result)
                readReport(data_buf[port], port);
        }
    }

    mips_memcpy(dst, ds34pad[port].data, size);
    ret = ds34pad[port].analog_btn & 1;

    if (ds34pad[port].type == SHANWAN) { // no LED, no motors: nothing to send
        ds34pad[port].update_rum = 0;
    } else if (ds34pad[port].update_rum) {
        ret = LEDRumble(ds34pad[port].oldled, ds34pad[port].lrum, ds34pad[port].rrum, port);
        if (ret == USB_RC_OK)
            TransferWait(ds34pad[port].cmd_sema);
        else
            DPRINTF("DS34USB: LEDRumble usb transfer error %d\n", ret);

        ds34pad[port].update_rum = 0;
    }

    SignalSema(ds34pad[port].sema);

    return ret;
}

void ds34usb_set_mode(int mode, int lock, int port)
{
    if (lock == 3)
        ds34pad[port].analog_btn = 3;
    else
        ds34pad[port].analog_btn = mode;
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

    WaitSema(ds34pad[port].sema);
    ret = ds34pad[port].status;
    SignalSema(ds34pad[port].sema);

    return ret;
}

int ds34usb_get_model(int port)
{
    int ret;

    WaitSema(ds34pad[port].sema);
    if (ds34pad[port].type == GUITAR_GH || ds34pad[port].type == GUITAR_RB) {
        ret = MODEL_GUITAR;
    } else {
        ret = MODEL_PS2;
    }
    SignalSema(ds34pad[port].sema);

    return ret;
}

int ds34usb_init(u8 pads, u8 options)
{
    int pad;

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
        ds34pad[pad].data_sema = -1;
        ds34pad[pad].data_pending = 0;
        ds34pad[pad].controlEndp = -1;
        ds34pad[pad].interruptEndp = -1;
        ds34pad[pad].enabled = (pads >> pad) & 1;
        ds34pad[pad].type = 0;

        ds34pad[pad].data[0] = 0xFF;
        ds34pad[pad].data[1] = 0xFF;
        ds34pad[pad].analog_btn = 0;

        mips_memset(&ds34pad[pad].data[2], 0x7F, 4);
        mips_memset(&ds34pad[pad].data[6], 0x00, 12);

        ds34pad[pad].sema = CreateMutex(IOP_MUTEX_UNLOCKED);
        ds34pad[pad].cmd_sema = CreateMutex(IOP_MUTEX_UNLOCKED);
        ds34pad[pad].data_sema = CreateMutex(IOP_MUTEX_LOCKED);

        if (ds34pad[pad].sema < 0 || ds34pad[pad].cmd_sema < 0 || ds34pad[pad].data_sema < 0) {
            DPRINTF("DS34USB: Failed to allocate I/O semaphore.\n");
            return 0;
        }
    }

    if (UsbRegisterDriver(&usb_driver) != USB_RC_OK) {
        DPRINTF("DS34USB: Error registering USB devices\n");
        return 0;
    }

    return 1;
}
