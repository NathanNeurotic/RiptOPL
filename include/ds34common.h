#ifndef _DS34COMMON_H_
#define _DS34COMMON_H_
#include <stdint.h>

#define USB_CLASS_WIRELESS_CONTROLLER 0xE0
#define USB_SUBCLASS_RF_CONTROLLER    0x01
#define USB_PROTOCOL_BLUETOOTH_PROG   0x01

#define SONY_VID            0x12ba // Sony
#define DS34_VID            0x054C // Sony Corporation
#define DS3_PID             0x0268 // PS3 Controller
#define DS4_PID             0x05C4 // PS4 Controller
#define DS4_PID_SLIM        0x09CC // PS4 Slim Controller
#define GUITAR_HERO_PS3_PID 0x0100 // PS3 Guitar Hero Guitar
#define ROCK_BAND_PS3_PID   0x0200 // PS3 Rock Band Guitar
// ShanWan 2563:0575 generic HID pad. The contributor describes a wireless PS2-style unit
// with an ANALOG mode switch, not a PS/Home button. This input-only path skips DS3 enable
// and LED/rumble reports. Source layout contributed by freergam3r: https://github.com/Fgr-35/Modified-drivers-for-usb-controller-in-opl/tree/a901ec6ac5b7a04bbb554698a48804854ec70f9a
#define SHANWAN_VID         0x2563 // ShenZhen ShanWan Technology
#define SHANWAN_PS3_PID     0x0575 // generic HID pad; legacy identifier retained for compatibility
#ifdef DS5_ENABLE
#define DS5_PID 0x0CE6 // PS5 DualSense Controller
#endif

// NOTE: struct member prefixed with "n" means it's active-low (i.e. value of 0 indicates button is pressed, value 1 is released)
enum DS2ButtonBitNumber {
    DS2BtnBit_Select = 0,
    DS2BtnBit_L3 = 1,
    DS2BtnBit_R3 = 2,
    DS2BtnBit_Start = 3,
    DS2BtnBit_Up = 4,
    DS2BtnBit_Right = 5,
    DS2BtnBit_Down = 6,
    DS2BtnBit_Left = 7,
    DS2BtnBit_L2 = 8,
    DS2BtnBit_R2 = 9,
    DS2BtnBit_L1 = 10,
    DS2BtnBit_R1 = 11,
    DS2BtnBit_Triangle = 12,
    DS2BtnBit_Circle = 13,
    DS2BtnBit_Cross = 14,
    DS2BtnBit_Square = 15,
};


enum DS2Buttons {
    DS2ButtonSelect = (1 << 0),
    DS2ButtonL3 = (1 << 1),
    DS2ButtonR3 = (1 << 2),
    DS2ButtonStart = (1 << 3),
    DS2ButtonUp = (1 << 4),
    DS2ButtonRight = (1 << 5),
    DS2ButtonDown = (1 << 6),
    DS2ButtonLeft = (1 << 7),
    DS2ButtonL2 = (1 << 8),
    DS2ButtonR2 = (1 << 9),
    DS2ButtonL1 = (1 << 10),
    DS2ButtonR1 = (1 << 11),
    DS2ButtonTriangle = (1 << 12),
    DS2ButtonCircle = (1 << 13),
    DS2ButtonCross = (1 << 14),
    DS2ButtonSquare = (1 << 15),
};

struct ds2report
{
    union
    {
        uint16_t nButtonState;
        struct
        {
            uint8_t nButtonStateL; // Main buttons low byte (active-low)
            uint8_t nButtonStateH; // Main buttons high byte (active-low)
        };
        struct
        {
            uint16_t nSelect   : 1;
            uint16_t nL3       : 1;
            uint16_t nR3       : 1;
            uint16_t nStart    : 1;
            uint16_t nUp       : 1;
            uint16_t nRight    : 1;
            uint16_t nDown     : 1;
            uint16_t nLeft     : 1;
            uint16_t nL2       : 1;
            uint16_t nR2       : 1;
            uint16_t nL1       : 1;
            uint16_t nR1       : 1;
            uint16_t nTriangle : 1;
            uint16_t nCircle   : 1;
            uint16_t nCross    : 1;
            uint16_t nSquare   : 1;
        };
    };
    uint8_t RightStickX;
    uint8_t RightStickY;
    uint8_t LeftStickX;
    uint8_t LeftStickY;

    uint8_t PressureRight;
    uint8_t PressureLeft;
    uint8_t PressureUp;
    uint8_t PressureDown;

    uint8_t PressureTriangle;
    uint8_t PressureCircle;
    uint8_t PressureCross;
    uint8_t PressureSquare;

    uint8_t PressureL1;
    uint8_t PressureR1;
    uint8_t PressureL2;
    uint8_t PressureR2;

} __attribute__((packed));

/**
 * Translate a ShanWan generic HID (SHANWAN_VID/SHANWAN_PS3_PID) report into DS2 pad data.
 * Current seven-byte interpretation, adapted from freergam3r (no report ID byte):
 *   in[0]: bit0 Triangle, bit1 Circle, bit2 Cross, bit3 Square, bit4 L1, bit5 R1, bit6 L2, bit7 R2
 *   in[1]: bit0 Select, bit1 Start, bit2 L3, bit3 R3
 *   in[2]: low nibble hat switch, 0 = up, clockwise to 7 = up-left, 8 and above = released
 *   in[3], in[4]: left stick X, Y      in[5], in[6]: right stick X, Y
 * Axis labels describe this parser; console/menu acceptance in both ANALOG modes is pending.
 * See docs/SHANWAN-CONTROLLER.md for evidence boundaries and capture requirements.
 * The pad has no pressure sensors: pressure is 255 while a button is held, as for the DS4.
 */
static inline void translate_pad_shanwan(const uint8_t *in, struct ds2report *out)
{
    static const uint8_t hat[9] = {0x10, 0x30, 0x20, 0x60, 0x40, 0xC0, 0x80, 0x90, 0x00}; // DS2 Up/Right/Down/Left bits
    uint8_t b1 = in[0], b2 = in[1], dir = in[2] & 0x0F;
    uint8_t low, high;

    if (dir > 8)
        dir = 8;

    low = (b2 & 0x01) | ((b2 & 0x04) >> 1) | ((b2 & 0x08) >> 1) | ((b2 & 0x02) << 2) | hat[dir]; // Select, L3, R3, Start, d-pad
    high = ((b1 & 0x40) >> 6) | ((b1 & 0x80) >> 6) | ((b1 & 0x10) >> 2) | ((b1 & 0x20) >> 2) |   // L2, R2, L1, R1
           ((b1 & 0x01) << 4) | ((b1 & 0x02) << 4) | ((b1 & 0x04) << 4) | ((b1 & 0x08) << 4);    // Triangle, Circle, Cross, Square

    out->nButtonStateL = ~low;
    out->nButtonStateH = ~high;

    out->RightStickX = in[5];
    out->RightStickY = in[6];
    out->LeftStickX = in[3];
    out->LeftStickY = in[4];

    out->PressureRight = (low & 0x20) ? 255 : 0;
    out->PressureLeft = (low & 0x80) ? 255 : 0;
    out->PressureUp = (low & 0x10) ? 255 : 0;
    out->PressureDown = (low & 0x40) ? 255 : 0;

    out->PressureTriangle = (b1 & 0x01) ? 255 : 0;
    out->PressureCircle = (b1 & 0x02) ? 255 : 0;
    out->PressureCross = (b1 & 0x04) ? 255 : 0;
    out->PressureSquare = (b1 & 0x08) ? 255 : 0;

    out->PressureL1 = (b1 & 0x10) ? 255 : 0;
    out->PressureR1 = (b1 & 0x20) ? 255 : 0;
    out->PressureL2 = (b1 & 0x40) ? 255 : 0;
    out->PressureR2 = (b1 & 0x80) ? 255 : 0;
}

// Xbox One / Series pads speak the Game Input Protocol (GIP). They are recognised by their
// interface signature, not by VID/PID, so any wired GIP pad is picked up.
#define GIP_INTF_CLASS      0xFF
#define GIP_INTF_SUBCLASS   0x47
#define GIP_INTF_PROTOCOL   0xD0
#define GIP_CMD_POWER       0x05
#define GIP_CMD_INPUT       0x20
#define GIP_OPT_INTERNAL    0x20
#define GIP_INPUT_LEN       18 // header (4) + payload bytes up to and including right stick Y
#define GIP_TRIGGER_DIGITAL 32

/**
 * Translate a GIP input report (command 0x20) into DS2 pad data. Layout, from linux xpad.c:
 *   in[0] command, in[1] options, in[2] sequence, in[3] payload length
 *   in[4]: bit2 Menu, bit3 View, bit4 A, bit5 B, bit6 X, bit7 Y
 *   in[5]: bit0 Up, bit1 Down, bit2 Left, bit3 Right, bit4 LB, bit5 RB, bit6 L3, bit7 R3
 *   in[6..7] LT (0-1023), in[8..9] RT (0-1023), in[10..17] LX, LY, RX, RY as s16 little endian
 * Mapping: A=Cross, B=Circle, X=Square, Y=Triangle, Menu=Start, View=Select, LB/RB=L1/R1.
 * The triggers feed L2/R2 as analog pressure and as a digital press above GIP_TRIGGER_DIGITAL.
 */
static inline void translate_pad_gip(const uint8_t *in, struct ds2report *out)
{
    const uint8_t b4 = in[4], b5 = in[5];
    const uint16_t lt = (uint16_t)(in[6] | (in[7] << 8)), rt = (uint16_t)(in[8] | (in[9] << 8));
    const int16_t lx = (int16_t)(in[10] | (in[11] << 8)), ly = (int16_t)(in[12] | (in[13] << 8));
    const int16_t rx = (int16_t)(in[14] | (in[15] << 8)), ry = (int16_t)(in[16] | (in[17] << 8));
    const uint8_t lt8 = (uint8_t)(lt >> 2), rt8 = (uint8_t)(rt >> 2);
    uint8_t low, high;

    low = ((b4 >> 3) & 1)                            // Select (View)
          | (((b5 >> 6) & 1) << 1)                   // L3
          | (((b5 >> 7) & 1) << 2)                   // R3
          | (((b4 >> 2) & 1) << 3)                   // Start (Menu)
          | ((b5 & 1) << 4)                          // Up
          | (((b5 >> 3) & 1) << 5)                   // Right
          | (((b5 >> 1) & 1) << 6)                   // Down
          | (((b5 >> 2) & 1) << 7);                  // Left
    high = (lt8 >= GIP_TRIGGER_DIGITAL ? 0x01 : 0)   // L2
           | (rt8 >= GIP_TRIGGER_DIGITAL ? 0x02 : 0) // R2
           | (((b5 >> 4) & 1) << 2)                  // L1 (LB)
           | (((b5 >> 5) & 1) << 3)                  // R1 (RB)
           | (((b4 >> 7) & 1) << 4)                  // Triangle (Y)
           | (((b4 >> 5) & 1) << 5)                  // Circle (B)
           | (((b4 >> 4) & 1) << 6)                  // Cross (A)
           | (((b4 >> 6) & 1) << 7);                 // Square (X)

    out->nButtonStateL = ~low;
    out->nButtonStateH = ~high;

    // PS2 sticks run 0x00 = left/up to 0xFF = right/down; the Y axis is inverted.
    out->RightStickX = (uint8_t)(128 + (rx >> 8));
    out->RightStickY = (uint8_t)(127 - (ry >> 8));
    out->LeftStickX = (uint8_t)(128 + (lx >> 8));
    out->LeftStickY = (uint8_t)(127 - (ly >> 8));

    out->PressureRight = (low & 0x20) ? 255 : 0;
    out->PressureLeft = (low & 0x80) ? 255 : 0;
    out->PressureUp = (low & 0x10) ? 255 : 0;
    out->PressureDown = (low & 0x40) ? 255 : 0;

    out->PressureTriangle = (high & 0x10) ? 255 : 0;
    out->PressureCircle = (high & 0x20) ? 255 : 0;
    out->PressureCross = (high & 0x40) ? 255 : 0;
    out->PressureSquare = (high & 0x80) ? 255 : 0;

    out->PressureL1 = (high & 0x04) ? 255 : 0;
    out->PressureR1 = (high & 0x08) ? 255 : 0;
    out->PressureL2 = lt8;
    out->PressureR2 = rt8;
}

// Wired Xbox 360 pads (and XInput clones) carry class 0xFF, subclass 0x5D, protocol 0x01 on their
// first interface. The wireless receiver (protocol 0x81) speaks another protocol and is not matched.
// Contributed by Fgr-35 (freergam3r): https://github.com/Fgr-35/opl-with-shanwan-x360-one-support-and-fix-for-gt4-IGR
#define XINPUT_INTF_CLASS    0xFF
#define XINPUT_INTF_SUBCLASS 0x5D
#define XINPUT_INTF_PROTOCOL 0x01
#define XINPUT_INPUT_LEN     14 // type, length, buttons (2), triggers (2), sticks (8)
#define XINPUT_RUMBLE_LEN    8
#define XINPUT_LED_LEN       3

/**
 * Translate a wired Xbox 360 input report into DS2 pad data. Layout, from linux xpad.c:
 *   in[0] 0x00 (input report), in[1] 0x14 (length)
 *   in[2]: bit0 Up, bit1 Down, bit2 Left, bit3 Right, bit4 Start, bit5 Back, bit6 L3, bit7 R3
 *   in[3]: bit0 LB, bit1 RB, bit2 Guide, bit4 A, bit5 B, bit6 X, bit7 Y
 *   in[4] LT, in[5] RT (0-255), in[6..13] LX, LY, RX, RY as s16 little endian (Y up is positive)
 * Mapping as for GIP: A=Cross, B=Circle, X=Square, Y=Triangle, Back=Select, LB/RB=L1/R1, and the
 * triggers feed L2/R2 as analog pressure and as a digital press above GIP_TRIGGER_DIGITAL.
 */
static inline void translate_pad_xinput(const uint8_t *in, struct ds2report *out)
{
    const uint8_t b2 = in[2], b3 = in[3], lt = in[4], rt = in[5];
    const int16_t lx = (int16_t)(in[6] | (in[7] << 8)), ly = (int16_t)(in[8] | (in[9] << 8));
    const int16_t rx = (int16_t)(in[10] | (in[11] << 8)), ry = (int16_t)(in[12] | (in[13] << 8));
    uint8_t low, high;

    low = ((b2 >> 5) & 1)                           // Select (Back)
          | (((b2 >> 6) & 1) << 1)                  // L3
          | (((b2 >> 7) & 1) << 2)                  // R3
          | (((b2 >> 4) & 1) << 3)                  // Start
          | ((b2 & 1) << 4)                         // Up
          | (((b2 >> 3) & 1) << 5)                  // Right
          | (((b2 >> 1) & 1) << 6)                  // Down
          | (((b2 >> 2) & 1) << 7);                 // Left
    high = (lt >= GIP_TRIGGER_DIGITAL ? 0x01 : 0)   // L2
           | (rt >= GIP_TRIGGER_DIGITAL ? 0x02 : 0) // R2
           | ((b3 & 1) << 2)                        // L1 (LB)
           | (((b3 >> 1) & 1) << 3)                 // R1 (RB)
           | (((b3 >> 7) & 1) << 4)                 // Triangle (Y)
           | (((b3 >> 5) & 1) << 5)                 // Circle (B)
           | (((b3 >> 4) & 1) << 6)                 // Cross (A)
           | (((b3 >> 6) & 1) << 7);                // Square (X)

    out->nButtonStateL = ~low;
    out->nButtonStateH = ~high;

    // PS2 sticks run 0x00 = left/up to 0xFF = right/down; the Y axis is inverted.
    out->RightStickX = (uint8_t)(128 + (rx >> 8));
    out->RightStickY = (uint8_t)(127 - (ry >> 8));
    out->LeftStickX = (uint8_t)(128 + (lx >> 8));
    out->LeftStickY = (uint8_t)(127 - (ly >> 8));

    out->PressureRight = (low & 0x20) ? 255 : 0;
    out->PressureLeft = (low & 0x80) ? 255 : 0;
    out->PressureUp = (low & 0x10) ? 255 : 0;
    out->PressureDown = (low & 0x40) ? 255 : 0;

    out->PressureTriangle = (high & 0x10) ? 255 : 0;
    out->PressureCircle = (high & 0x20) ? 255 : 0;
    out->PressureCross = (high & 0x40) ? 255 : 0;
    out->PressureSquare = (high & 0x80) ? 255 : 0;

    out->PressureL1 = (high & 0x04) ? 255 : 0;
    out->PressureR1 = (high & 0x08) ? 255 : 0;
    out->PressureL2 = lt;
    out->PressureR2 = rt;
}

struct ds3report
{
    union
    {
        uint16_t ButtonState;
        struct
        {
            uint8_t ButtonStateL; // Main buttons low byte
            uint8_t ButtonStateH; // Main buttons high byte
        };
        struct
        {
            uint16_t Select   : 1;
            uint16_t L3       : 1;
            uint16_t R3       : 1;
            uint16_t Start    : 1;
            uint16_t Up       : 1;
            uint16_t Right    : 1;
            uint16_t Down     : 1;
            uint16_t Left     : 1;
            uint16_t L2       : 1;
            uint16_t R2       : 1;
            uint16_t L1       : 1;
            uint16_t R1       : 1;
            uint16_t Triangle : 1;
            uint16_t Circle   : 1;
            uint16_t Cross    : 1;
            uint16_t Square   : 1;
        };
    };
    uint8_t PSButton;         // PS button
    uint8_t Reserved1;        // Unknown
    uint8_t LeftStickX;       // left Joystick X axis 0 - 255, 128 is mid
    uint8_t LeftStickY;       // left Joystick Y axis 0 - 255, 128 is mid
    uint8_t RightStickX;      // right Joystick X axis 0 - 255, 128 is mid
    uint8_t RightStickY;      // right Joystick Y axis 0 - 255, 128 is mid
    uint8_t Reserved2[4];     // Unknown
    uint8_t PressureUp;       // digital Pad Up button Pressure 0 - 255
    uint8_t PressureRight;    // digital Pad Right button Pressure 0 - 255
    uint8_t PressureDown;     // digital Pad Down button Pressure 0 - 255
    uint8_t PressureLeft;     // digital Pad Left button Pressure 0 - 255
    uint8_t PressureL2;       // digital Pad L2 button Pressure 0 - 255
    uint8_t PressureR2;       // digital Pad R2 button Pressure 0 - 255
    uint8_t PressureL1;       // digital Pad L1 button Pressure 0 - 255
    uint8_t PressureR1;       // digital Pad R1 button Pressure 0 - 255
    uint8_t PressureTriangle; // digital Pad Triangle button Pressure 0 - 255
    uint8_t PressureCircle;   // digital Pad Circle button Pressure 0 - 255
    uint8_t PressureCross;    // digital Pad Cross button Pressure 0 - 255
    uint8_t PressureSquare;   // digital Pad Square button Pressure 0 - 255
    uint8_t Reserved3[3];     // Unknown
    uint8_t Charge;           // charging status ? 02 = charge, 03 = normal
    uint8_t Power;            // Battery status ? 05=full - 02=dying, 01=just before shutdown, EE=charging
    uint8_t Connection;       // Connection Type ? 14 when operating by bluetooth, 10 when operating by bluetooth with cable plugged in, 16 when bluetooh and rumble
    uint8_t Reserved4[9];     // Unknown
    int16_t AccelX;
    int16_t AccelY;
    int16_t AccelZ;
    int16_t GyroZ;

} __attribute__((packed));

struct ds3guitarreport
{
    union
    {
        uint16_t ButtonState;
        struct
        {
            uint8_t ButtonStateL; // Main buttons low byte
            uint8_t ButtonStateH; // Main buttons high byte
        };
        struct
        {
            uint16_t Blue      : 1;
            uint16_t Green     : 1;
            uint16_t Red       : 1;
            uint16_t Yellow    : 1;
            uint16_t Orange    : 1;
            uint16_t StarPower : 1;
            uint16_t           : 1;
            uint16_t           : 1;
            uint16_t Select    : 1;
            uint16_t Start     : 1;
            uint16_t           : 1;
            uint16_t           : 1;
            uint16_t PSButton  : 1;
            uint16_t           : 1;
            uint16_t           : 1;
            uint16_t           : 1;
        };
    };
    uint8_t Dpad; // hat format, 0x08 is released, 0=N, 1=NE, 2=E, 3=SE, 4=S, 5=SW, 6=W, 7=NW
    uint8_t : 8;
    uint8_t : 8;
    uint8_t Whammy; // Whammy axis 0 - 255, 128 is mid
    uint8_t : 8;
    uint8_t PressureRightYellow; // digital Pad Right + Yellow button Pressure 0 - 255 (if both are pressed, then they cancel eachother out)
    uint8_t PressureLeft;        // digital Pad Left button Pressure 0 - 255
    uint8_t PressureUpGreen;     // digital Pad Up + Green button Pressure 0 - 255 (if both are pressed, then they cancel eachother out)
    uint8_t PressureDownOrange;  // digital Pad Down + Orange button Pressure 0 - 255 (if both are pressed, then they cancel eachother out)
    uint8_t PressureBlue;        // digital Pad Blue button Pressure 0 - 255
    uint8_t PressureRed;         // digital Pad Red button Pressure 0 - 255
    uint8_t Reserved3[6];        // Unknown
    int16_t AccelX;
    int16_t AccelZ;
    int16_t AccelY;
    int16_t GyroZ;

} __attribute__((packed));

enum DS4DpadDirections {
    DS4DpadDirectionN = 0,
    DS4DpadDirectionNE,
    DS4DpadDirectionE,
    DS4DpadDirectionSE,
    DS4DpadDirectionS,
    DS4DpadDirectionSW,
    DS4DpadDirectionW,
    DS4DpadDirectionNW,
    DS4DpadDirectionReleased,
};

struct ds4report
{
    uint8_t ReportID;
    uint8_t LeftStickX;   // left Joystick X axis 0 - 255, 128 is mid
    uint8_t LeftStickY;   // left Joystick Y axis 0 - 255, 128 is mid
    uint8_t RightStickX;  // right Joystick X axis 0 - 255, 128 is mid
    uint8_t RightStickY;  // right Joystick Y axis 0 - 255, 128 is mid
    uint8_t Dpad     : 4; // hat format, 0x08 is released, 0=N, 1=NE, 2=E, 3=SE, 4=S, 5=SW, 6=W, 7=NW
    uint8_t Square   : 1;
    uint8_t Cross    : 1;
    uint8_t Circle   : 1;
    uint8_t Triangle : 1;
    uint8_t L1       : 1;
    uint8_t R1       : 1;
    uint8_t L2       : 1;
    uint8_t R2       : 1;
    uint8_t Share    : 1;
    uint8_t Option   : 1;
    uint8_t L3       : 1;
    uint8_t R3       : 1;
    uint8_t PSButton : 1;
    uint8_t TPad     : 1;
    uint8_t Counter1 : 6; // counts up by 1 per report
    uint8_t PressureL2;   // digital Pad L2 button Pressure 0 - 255
    uint8_t PressureR2;   // digital Pad R2 button Pressure 0 - 255
    uint8_t Counter2;
    uint8_t Counter3;
    uint8_t Battery; // battery level from 0x00 to 0xff
    int16_t AccelX;
    int16_t AccelY;
    int16_t AccelZ;
    int16_t GyroZ;
    int16_t GyroY;
    int16_t GyroX;
    uint8_t Reserved1[5];    // Unknown
    uint8_t Power       : 4; // from 0x0 to 0xA - charging, 0xB - charged
    uint8_t Usb_plugged : 1;
    uint8_t Headphones  : 1;
    uint8_t Microphone  : 1;
    uint8_t Padding     : 1;
    uint8_t Reserved2[2];        // Unknown
    uint8_t TPpack;              // number of trackpad packets (0x00 to 0x04)
    uint8_t PackCounter;         // packet counter
    uint8_t Finger1ID      : 7;  // counter
    uint8_t nFinger1Active : 1;  // 0 - active, 1 - unactive
    uint16_t Finger1X      : 12; // finger 1 coordinates resolution 1920x943
    uint16_t Finger1Y      : 12;
    uint8_t Finger2ID      : 7;
    uint8_t nFinger2Active : 1;
    uint16_t Finger2X      : 12; // finger 2 coordinates resolution 1920x943
    uint16_t Finger2Y      : 12;

} __attribute__((packed));

#ifdef DS5_ENABLE
// PS5 DualSense USB extended input report (transplanted verbatim from wOPL). Only compiled
// when DUALSENSE=1 -- the layout differs from DS4, so DS5 gets its own parse branch.
struct ds5report
{
    uint8_t ReportID;
    uint8_t LeftStickX;
    uint8_t LeftStickY;
    uint8_t RightStickX;
    uint8_t RightStickY;
    uint8_t PressureL2;
    uint8_t PressureR2;
    uint8_t Counter1;
    uint8_t Dpad       : 4;
    uint8_t Square     : 1;
    uint8_t Cross      : 1;
    uint8_t Circle     : 1;
    uint8_t Triangle   : 1;
    uint8_t L1         : 1;
    uint8_t R1         : 1;
    uint8_t L2         : 1;
    uint8_t R2         : 1;
    uint8_t Create     : 1;
    uint8_t Option     : 1;
    uint8_t L3         : 1;
    uint8_t R3         : 1;
    uint8_t PSButton   : 1;
    uint8_t TPad       : 1;
    uint8_t Microphone : 1;
    uint8_t Reserved2  : 1;
    uint8_t Reserved3  : 4;
    uint8_t Reserved4;
    uint32_t Counter2;
    int16_t GyroX;
    int16_t GyroY;
    int16_t GyroZ;
    int16_t AccelX;
    int16_t AccelY;
    int16_t AccelZ;
    uint32_t SensorTimestamp;
    uint8_t Temperature;
    uint32_t Finger1ID      : 7;
    uint32_t nFinger1Active : 1;
    uint32_t Finger1X       : 12;
    uint32_t Finger1Y       : 12;
    uint32_t Finger2ID      : 7;
    uint32_t nFinger2Active : 1;
    uint32_t Finger2X       : 12;
    uint32_t Finger2Y       : 12;
    uint8_t Reserved7[12];
    uint8_t Battery     : 4;
    uint8_t Power       : 4;
    uint8_t Reserved8   : 4;
    uint8_t Usb_plugged : 1;
    uint8_t Reserved9   : 3;
    uint8_t Reserved10[9];
} __attribute__((packed));
#endif

/**
 * Translate DS3 pad data into DS2 pad data.
 * @param in DS3 report
 * @param out DS2 report
 * @param pressure_emu set to 1 to extrapolate digital buttons into button pressure
 * NOTE: if set to 0, ds3report must be large enough for that data to be read!
 */
void translate_pad_ds3(const struct ds3report *in, struct ds2report *out, uint8_t pressure_emu);

/**
 * Translate PS3 Guitar pad data into DS2 Guitar pad data.
 * @param in PS3 Guitar report
 * @param out PS2 Guitar report
 * @param guitar_hero_format set to 1 if this is a guitar hero guitar, set to 0 if this is a rock band guitar
 */
void translate_pad_guitar(const struct ds3guitarreport *in, struct ds2report *out, uint8_t guitar_hero_format);

/**
 * Translate DS3 pad data into DS2 pad data.
 * @param in DS4 report
 * @param out DS2 report
 * @param have_touchpad set to 1 if input report has touchpad data
 * NOTE: if set to 1, ds4report must be large enough for that data to be read!
 */
void translate_pad_ds4(const struct ds4report *in, struct ds2report *out, uint8_t have_touchpad);

#endif
