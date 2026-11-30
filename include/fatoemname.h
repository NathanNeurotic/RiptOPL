#ifndef __FATOEMNAME_H
#define __FATOEMNAME_H

// POPSTARTER resets the IOP and finds the game with its own FAT driver (BDMAssault's FatFs), which
// takes names in code page 869; ours lists UTF-8 (RiptOPL #594). The name handed to it therefore
// goes out in its encoding, which is also what went out before the menu listed UTF-8. Neutrino and
// Ember are started on the menu's own driver (-qb, keep-IOP) and take the UTF-8 name as it is.
//
// The upper half of FatFs's own table (ffunicode.c uc869), copied as is: the match has to be the
// one their driver makes, slips included.
static const unsigned short fatOem869[128] = {
    0x00B7, 0x00B7, 0x00B7, 0x00B7, 0x00B7, 0x00B7, 0x0386, 0x00B7, 0x00B7, 0x00AC, 0x00A6, 0x2018, 0x2019, 0x0388, 0x2015, 0x0389,
    0x038A, 0x03AA, 0x038C, 0x00B7, 0x00B7, 0x038E, 0x03AB, 0x00A9, 0x038F, 0x00B2, 0x00B3, 0x03AC, 0x00A3, 0x03AD, 0x03AE, 0x03AF,
    0x03CA, 0x0390, 0x03CC, 0x03CD, 0x0391, 0x0392, 0x0393, 0x0394, 0x0395, 0x0396, 0x0397, 0x00BD, 0x0398, 0x0399, 0x00AB, 0x00BB,
    0x2591, 0x2592, 0x2593, 0x2502, 0x2524, 0x039A, 0x039B, 0x039C, 0x039D, 0x2563, 0x2551, 0x2557, 0x255D, 0x039E, 0x039F, 0x2510,
    0x2514, 0x2534, 0x252C, 0x251C, 0x2500, 0x253C, 0x0A30, 0x03A1, 0x255A, 0x2554, 0x2569, 0x2566, 0x2560, 0x2550, 0x256C, 0x03A3,
    0x03A4, 0x03A5, 0x03A6, 0x03A7, 0x03A8, 0x03A9, 0x03B1, 0x03B2, 0x03B3, 0x2518, 0x250C, 0x2588, 0x2584, 0x03B4, 0x03B5, 0x2580,
    0x03B6, 0x03B7, 0x03B8, 0x03B9, 0x03BA, 0x03BB, 0x03BC, 0x03BD, 0x03BE, 0x03BF, 0x03C0, 0x03C1, 0x03C3, 0x03C2, 0x03C4, 0x0384,
    0x00AD, 0x00B1, 0x03C5, 0x03C6, 0x03C7, 0x00A7, 0x03C8, 0x0385, 0x00B0, 0x00A8, 0x03C9, 0x03CB, 0x03B0, 0x03CE, 0x25A0, 0x00A0};

// UTF-8 to code page 869, in place (the result is never longer). 1 = done; plain English text is
// left as it is. 0 = a character has no code page 869 form, so that driver cannot open the name at
// all; the text is then partly converted and must not be used.
static inline int fatOemName(char *text)
{
    const unsigned char *in = (const unsigned char *)text;
    unsigned char *out = (unsigned char *)text;

    while (*in != '\0') {
        unsigned int c = *in++;
        if (c >= 0x80) {
            // Every character the table holds is two or three UTF-8 bytes.
            if ((c & 0xE0) == 0xC0 && (in[0] & 0xC0) == 0x80) {
                c = ((c & 0x1F) << 6) | (in[0] & 0x3F);
                in += 1;
            } else if ((c & 0xF0) == 0xE0 && (in[0] & 0xC0) == 0x80 && (in[1] & 0xC0) == 0x80) {
                c = ((c & 0x0F) << 12) | ((in[0] & 0x3F) << 6) | (in[1] & 0x3F);
                in += 2;
            } else
                return 0;
            int i = 0;
            while (i < 128 && fatOem869[i] != c)
                i++;
            if (i == 128)
                return 0;
            c = 0x80 + i;
        }
        *out++ = (unsigned char)c;
    }
    *out = '\0';
    return 1;
}

#endif
