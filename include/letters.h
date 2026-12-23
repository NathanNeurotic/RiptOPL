/*
 * The letter menu's one rule (hold L1 / R1 in a game list, menusys.cpp), here so the host tests can check it.
 */
#ifndef LETTERS_H
#define LETTERS_H

#include <string.h>

// The letter a title stands under in a list sorted by title: its first letter as a capital, "#" for a digit or a
// sign, and outside A to Z the first character as it is (UTF-8, up to four bytes). A tag in front, such as [APP],
// does not count.
static inline void titleLetter(const char *title, char letter[5])
{
    const char *tag = title[0] == '[' ? strchr(title, ']') : NULL;
    if (tag != NULL)
        title = tag + 1 + strspn(tag + 1, " ");
    const char c = title[0];
    int n = 1;
    if (c & 0x80) {
        letter[0] = c;
        while (n < 4 && (title[n] & 0xC0) == 0x80) {
            letter[n] = title[n];
            n++;
        }
    } else if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))
        letter[0] = c & ~0x20;
    else
        letter[0] = '#';
    letter[n] = '\0';
}

#endif
