/* Host harness: OPENSHARE and the share list say which stage of the connection failed, so the menu
   can name it (ethsupport.cpp maps them to its 300 / 301 / 303 / 306 errors) instead of reporting
   every failure as "Cannot open SMB share".
     -SMB_DEVCTL_LOGON_ERR_CONN   nothing listens on the port
     -SMB_DEVCTL_LOGON_ERR_LOGON  wrong password
     -ENOENT                      a share the server does not have
     -SMB_DEVCTL_LOGON_ERR_PROT   the server refuses 2.0.2/2.1 and 3.0/3.0.2 (argv[6] "prot": run.sh
                                  starts Samba with min protocol SMB3_11 for this)
   It includes smb2man.c, as keepalive.c does. Built and run by run.sh. */
#include <stdio.h>
#include <string.h>

#include "smb2man.c"

int AddDrv(iop_device_t *d)
{
    return d->ops->init(d);
}
int DelDrv(const char *n)
{
    (void)n;
    return 0;
}

static int fails;
#define CHECK(c, ...)         \
    do {                      \
        if (!(c)) {           \
            fails++;          \
            printf("FAIL: "); \
        } else {              \
            printf("ok: ");   \
        }                     \
        printf(__VA_ARGS__);  \
        printf("\n");         \
    } while (0)

#define OPS (&smb2man_ops)

static int logon(const char *ip, int port, const char *user, const char *pw)
{
    smbLogOn_in_t l;

    memset(&l, 0, sizeof(l));
    strcpy(l.serverIP, ip);
    l.serverPort = port;
    strcpy(l.User, user);
    l.PasswordType = PLAINTEXT_PASSWORD;
    strcpy(l.Password, pw);
    return OPS->devctl(NULL, "", SMB_DEVCTL_LOGON, &l, sizeof(l), NULL, 0);
}

static int openshare(const char *name)
{
    smbOpenShare_in_t o;

    memset(&o, 0, sizeof(o));
    strcpy(o.ShareName, name);
    o.PasswordType = NO_PASSWORD;
    return OPS->devctl(NULL, "", SMB_DEVCTL_OPENSHARE, &o, sizeof(o), NULL, 0);
}

static int sharelist(void)
{
    static ShareEntry_t shares[8] __attribute__((aligned(64)));
    smbGetShareList_in_t gl = {shares, 8};

    return OPS->devctl(NULL, "", SMB_DEVCTL_GETSHARELIST, &gl, sizeof(gl), NULL, 0);
}

int main(int argc, char **argv)
{
    /* argv: ip port user password share [prot] */
    const char *ip, *user, *pw, *share;
    int port, rv;

    if (argc < 6) {
        printf("usage: stages ip port user password share [prot]\n");
        return 2;
    }
    ip = argv[1];
    port = atoi(argv[2]);
    user = argv[3];
    pw = argv[4];
    share = argv[5];

    CHECK(smb2man_start(0, NULL) == 0, "module start");

    if (argc > 6 && strcmp(argv[6], "prot") == 0) {
        CHECK(logon(ip, port, user, pw) == 0, "logon stores the server");
        rv = openshare(share);
        CHECK(rv == -SMB_DEVCTL_LOGON_ERR_PROT && smb2 == NULL, "no dialect in common: OPENSHARE says so (%d)", rv);
        rv = sharelist();
        CHECK(rv == -SMB_DEVCTL_LOGON_ERR_PROT, "no dialect in common: the share list says so (%d)", rv);
        OPS->devctl(NULL, "", SMB_DEVCTL_LOGOFF, NULL, 0, NULL, 0);
        return fails ? 1 : 0;
    }

    CHECK(logon(ip, port, user, pw) == 0 && openshare(share) == 0, "the right password opens the share");
    CHECK(OPS->devctl(NULL, "", SMB_DEVCTL_LOGOFF, NULL, 0, NULL, 0) == 0, "logoff");

    CHECK(logon(ip, port, user, "wrong") == 0, "logon with a wrong password stores it");
    rv = openshare(share);
    CHECK(rv == -SMB_DEVCTL_LOGON_ERR_LOGON && smb2 == NULL, "wrong password: OPENSHARE says logon (%d)", rv);
    rv = sharelist();
    CHECK(rv == -SMB_DEVCTL_LOGON_ERR_LOGON, "wrong password: the share list says logon (%d)", rv);

    CHECK(logon(ip, port, user, pw) == 0, "logon again");
    rv = openshare("NOSUCHSHARE");
    CHECK(rv == -ENOENT && smb2 == NULL, "a missing share: OPENSHARE says share (%d)", rv);

    /* A port nothing listens on, next to the server's: refused at once on the host. */
    CHECK(logon(ip, port + 1, user, pw) == 0, "logon to a closed port");
    rv = openshare(share);
    CHECK(rv == -SMB_DEVCTL_LOGON_ERR_CONN && smb2 == NULL, "closed port: OPENSHARE says connection (%d)", rv);
    rv = sharelist();
    CHECK(rv == -SMB_DEVCTL_LOGON_ERR_CONN, "closed port: the share list says connection (%d)", rv);

    OPS->devctl(NULL, "", SMB_DEVCTL_LOGOFF, NULL, 0, NULL, 0);
    return fails ? 1 : 0;
}
