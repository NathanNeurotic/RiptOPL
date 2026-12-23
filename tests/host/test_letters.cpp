// letters: which letter of the letter menu a title stands under (include/letters.h).
#include "check.h"
#include "../../include/letters.h"
#include <string.h>

static bool under(const char *title, const char *expected)
{
    char letter[5];
    memset(letter, 'x', sizeof(letter));
    titleLetter(title, letter);
    return strcmp(letter, expected) == 0;
}

int main()
{
    // Capitals and small letters stand together, as strcasecmp sorts them.
    CHECK(under("Gran Turismo 4", "G"));
    CHECK(under("gitaroo Man", "G"));
    CHECK(under("a", "A"));
    CHECK(under("Zone of the Enders", "Z"));

    // Digits and signs share one entry, and so does a title without any text.
    CHECK(under("007 - Nightfire", "#"));
    CHECK(under(".hack//INFECTION", "#"));
    CHECK(under(" Okami", "#"));
    CHECK(under("", "#"));

    // A tag in front does not count, but its length is known: with another tag the letters start again.
    char letter[5];
    CHECK(titleLetter("[APP] uLaunchELF", letter) == 6);
    CHECK(titleLetter("[EMU]PicoDrive", letter) == 5);
    CHECK(titleLetter("[no end", letter) == 0);
    CHECK(titleLetter("Okami", letter) == 0);
    CHECK(under("[APP] uLaunchELF", "U"));
    CHECK(under("[EMU]PicoDrive", "P"));
    CHECK(under("[GME] 2004scape", "#"));
    CHECK(under("[SYS]", "#"));
    CHECK(under("[no end", "#"));

    // Outside A to Z: the first character, whole.
    CHECK(under("\xC3\x89toile", "\xC3\x89"));                        // two bytes
    CHECK(under("\xD0\x91\xD1\x80\xD0\xB0\xD1\x82", "\xD0\x91"));     // Cyrillic
    CHECK(under("\xE5\xA4\xA7\xE7\xA5\x9E", "\xE5\xA4\xA7"));         // three bytes
    CHECK(under("\xF0\x9F\x8E\xAE game", "\xF0\x9F\x8E\xAE"));        // four bytes
    CHECK(under("\xE5", "\xE5"));                                     // cut off: never past the end
    CHECK(under("\xE5\xA4\xA7\x80\x80\x80\x80", "\xE5\xA4\xA7\x80")); // broken: never past four bytes

    TEST_DONE("letters");
}
