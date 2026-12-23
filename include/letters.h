/*
 * The letter menu's one rule (hold L1 / R1 in a game list, menusys.cpp), here so the host tests can check it.
 */
#ifndef LETTERS_H
#define LETTERS_H

#include <string.h>

// The letter a title stands under in a list sorted by title: its first letter as a capital, "#" for a digit or a
// sign, and outside A to Z the first character as it is (UTF-8, up to four bytes). A tag in front, such as [APP],
// does not count; returned is its length.
static inline int titleLetter(const char *title, char letter[5])
{
    const char *end = title[0] == '[' ? strchr(title, ']') : NULL;
    const int tag = end != NULL ? (int)(end + 1 + strspn(end + 1, " ") - title) : 0;
    title += tag;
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
    return tag;
}

#endif
