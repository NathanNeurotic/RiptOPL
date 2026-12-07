/* Host harness for modules/network/smb2man/smb2man.c: a failed OPENSHARE (and share list) must name the
   stage that failed, as the menu maps it (ethsupport.cpp smbErrorFromDriver): no TCP connection, no SMB
   dialect in common, logon refused, share refused. Built and run by run.sh.
   argv: ip port user password share expected, where expected is conn, prot, logon, share or ok. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include "iomanX.h"
#include "ps2smb.h"
#include "smb2man_devctl.h"

static iop_device_t *dev;
int AddDrv(iop_device_t *d)
{
    dev = d;
    return d->ops->init(d);
}
int DelDrv(const char *n)
{
    (void)n;
    return 0;
}
int smb2man_start(int argc, char *argv[]);

#define OPS dev->ops

int main(int argc, char **argv)
{
    smbLogOn_in_t l;
    smbOpenShare_in_t o;
    static ShareEntry_t shares[8] __attribute__((aligned(64)));
    smbGetShareList_in_t gl = {shares, 8};
    int want, rv, ns, fails = 0;

    if (argc < 7) {
        fprintf(stderr, "usage\n");
        return 2;
    }
    if (!strcmp(argv[6], "conn"))
        want = -SMB_DEVCTL_LOGON_ERR_CONN;
    else if (!strcmp(argv[6], "prot"))
        want = -SMB_DEVCTL_LOGON_ERR_PROT;
    else if (!strcmp(argv[6], "logon"))
        want = -SMB_DEVCTL_LOGON_ERR_LOGON;
    else if (!strcmp(argv[6], "share"))
        want = -ENOENT;
    else
        want = 0;

    if (smb2man_start(0, NULL) != 0)
        return 2;
    memset(&l, 0, sizeof(l));
    strcpy(l.serverIP, argv[1]);
    l.serverPort = atoi(argv[2]);
    strcpy(l.User, argv[3]);
    l.PasswordType = PLAINTEXT_PASSWORD;
    strcpy(l.Password, argv[4]);
    if (OPS->devctl(NULL, "", SMB_DEVCTL_LOGON, &l, sizeof(l), NULL, 0) != 0)
        return 2;

    memset(&o, 0, sizeof(o));
    strcpy(o.ShareName, argv[5]);
    o.PasswordType = NO_PASSWORD;
    rv = OPS->devctl(NULL, "", SMB_DEVCTL_OPENSHARE, &o, sizeof(o), NULL, 0);
    printf("%s: OPENSHARE %s returned %d, expected %d\n", rv == want ? "ok" : "FAIL", argv[5], rv, want);
    fails += rv != want;

    // The share list connects IPC$ on its own session, so a share error does not apply to it.
    if (want != -ENOENT) {
        ns = OPS->devctl(NULL, "", SMB_DEVCTL_GETSHARELIST, &gl, sizeof(gl), NULL, 0);
        if (want == 0) {
            printf("%s: share list returned %d\n", ns > 0 ? "ok" : "FAIL", ns);
            fails += ns <= 0;
        } else {
            printf("%s: share list returned %d, expected %d\n", ns == want ? "ok" : "FAIL", ns, want);
            fails += ns != want;
        }
    }
    return fails ? 1 : 0;
}
