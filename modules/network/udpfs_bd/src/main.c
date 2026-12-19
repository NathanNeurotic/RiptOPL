#include <loadcore.h>
#include <irx.h>
#include <sysclib.h>

#include "main.h"
#include "udpfs_core.h"

#ifdef FEATURE_UDPFS_BD
int udpfs_bd_init(void);
#endif
#ifdef FEATURE_UDPFS_IOMAN
int udpfs_init(void);
#endif
#ifdef FEATURE_UDPFS_FHI
int fhi_init(void);
#endif

IRX_ID(MODNAME, 0x2, 0x1A);

#ifdef FEATURE_UDPFS_FHI
extern struct irx_export_table _exp_fhi __attribute__((section("data")));
#endif

/* Reads "A.B.C.D" into *ip, IP_ADDR order. Anything else returns 0 and leaves *ip alone. */
static int parse_server_ip(const char *s, uint32_t *ip)
{
    int cp = 0;
    int digits = 0;
    uint32_t part[4] = {0, 0, 0, 0};

    while (*s != '\0') {
        if (*s == '.') {
            if (digits == 0 || cp >= 3)
                return 0;
            cp++;
            digits = 0;
        } else if (*s >= '0' && *s <= '9') {
            part[cp] = (part[cp] * 10) + (uint32_t)(*s - '0');
            if (part[cp] > 255)
                return 0;
            digits++;
        } else {
            return 0;
        }
        s++;
    }

    if (cp != 3 || digits == 0)
        return 0;

    *ip = (part[0] << 24) | (part[1] << 16) | (part[2] << 8) | part[3];
    return 1;
}

/* Patched by OPL before in-game BDM_UFS_MODE handoff so ee_core needs no extra config bytes.
 * An explicit server= module argument overrides this value. */
static volatile struct
{
    uint32_t magic0;
    uint32_t magic1;
    uint32_t server_ip;
} udpfs_bd_default_server = {0x55465353u, 0x42444950u, 0u}; /* "UFSS", "BDIP" */

int _start(int argc, char *argv[])
{
    int i;

    udpfs_core_set_server(udpfs_bd_default_server.server_ip);

    for (i = 1; i < argc; i++) {
        uint32_t ip;

        /* An address that cannot be read does not open the session to every server. */
        if (!strncmp(argv[i], "server=", 7) && parse_server_ip(&argv[i][7], &ip))
            udpfs_core_set_server(ip);
    }

    /* Start udpfs as local IOP file system: "udpfs:" */
#ifdef FEATURE_UDPFS_IOMAN
    udpfs_init();
#endif

    /* Start udpfs as BDM block device */
#ifdef FEATURE_UDPFS_BD
    udpfs_bd_init();
#endif

    /* Start udpfs FHI interface */
#ifdef FEATURE_UDPFS_FHI
    if (RegisterLibraryEntries(&_exp_fhi) != 0) {
        M_DEBUG("udpfs: module already loaded\n");
        return MODULE_NO_RESIDENT_END;
    }
    fhi_init();
#endif

    return MODULE_RESIDENT_END;
}
