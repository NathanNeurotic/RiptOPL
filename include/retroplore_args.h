#ifndef RETROPLORE_ARGS_H
#define RETROPLORE_ARGS_H

#include "include/elfldr_args.h"
#include <stdio.h>
#include <string.h>

enum { RETROPLORE_093 = 1,
       RETROPLORE_093PLUS = 2 };

struct RetroploreArgs
{
    char dvd[261];
    char compat[13];
    char extra[256];
    char *argv[12];
    int argc;

    bool add(const char *arg)
    {
        if (argc == (int)(sizeof(argv) / sizeof(argv[0])))
            return false;
        argv[argc++] = const_cast<char *>(arg);
        return true;
    }

    // Split a per-game edit into arguments. Quotes group a value with spaces;
    // backslashes stay literal so PS2 device paths survive.
    const char *appendOptions(const char *options, int profile, bool ata)
    {
        if (strlen(options) >= sizeof(extra))
            return "retrOPLore arguments are too long.";
        char *out = extra;
        const char *in = options;
        const char *valueFlags[] = {"-elf=", "-coredir=", "-mc0=", "-mc1=", "-exit=", "-media=", "-layer1=", "-discid=", "-gsm=", "-lba="};
        while (*in != '\0') {
            in += strspn(in, " \t");
            if (*in == '\0')
                break;
            char *token = out;
            char quote = '\0';
            while (*in != '\0') {
                const char ch = *in++;
                if (ch == '"' || ch == '\'') {
                    if (!quote)
                        quote = ch;
                    else if (ch == quote)
                        quote = '\0';
                    else
                        *out++ = ch;
                } else if (!quote && (ch == ' ' || ch == '\t')) {
                    break;
                } else {
                    *out++ = ch;
                }
            }
            if (quote)
                return "Close the quoted retrOPLore argument.";
            *out++ = '\0';
            bool valid = !strcmp(token, "-dbc") || (profile == RETROPLORE_093PLUS && !strcmp(token, "-logo"));
            for (const char *flag : valueFlags) {
                const size_t len = strlen(flag);
                if (!strncmp(token, flag, len) && token[len])
                    valid = true;
            }
            if (ata)
                valid = valid || !strcmp(token, "-hdpro") || !strncmp(token, "-lba48=", 7) || !strncmp(token, "-hdd-spindown=", 14);
            if (!valid)
                return "Unsupported retrOPLore option. Check the CLI guide.";
            if (!add(token))
                return "Too many retrOPLore arguments for the PS2 handoff.";
        }
        return nullptr;
    }

    const char *build(const char *elf, const char *backend, const char *image, int profile, int modes,
                      const char *options, const char *const *deviceArgs, bool split)
    {
        argc = 0;
        const int len = snprintf(dvd, sizeof(dvd), "-dvd=%s", image);
        if (len < 0 || len >= (int)sizeof(dvd))
            return "The game path is too long for retrOPLore.";
        add(elf);
        add(backend);
        add(dvd);
        add(profile == RETROPLORE_093 ? "-core=093" : "-core=093plus");
        if (split)
            add("-ul");
        strcpy(compat, "-gc=");
        size_t pos = 4;
        const int count = profile == RETROPLORE_093 ? 8 : 7;
        for (int i = 0; i < count; ++i) {
            if (modes & (1 << i))
                compat[pos++] = '1' + i;
        }
        compat[pos] = '\0';
        if (pos != 4)
            add(compat);
        for (; deviceArgs != nullptr && *deviceArgs != nullptr; ++deviceArgs) {
            if (!add(*deviceArgs))
                return "Too many retrOPLore arguments for the PS2 handoff.";
        }
        const char *error = appendOptions(options, profile, !strcmp(backend, "-bsd=ata"));
        if (error != nullptr)
            return error;
        return elfldrArgsFit(elf, argc, argv, "-reset-iop", nullptr) ? nullptr : "retrOPLore arguments exceed the PS2 handoff limit.";
    }
};

#endif
