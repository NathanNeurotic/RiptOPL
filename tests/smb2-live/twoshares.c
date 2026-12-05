/* Host harness for smb2man.c's second share, smb1: (iomanX unit 1): the menu's Ember Share, a second
   TREE CONNECT on the session smb0: opened. It includes smb2man.c, as keepalive.c does, so it can cut
   the session and run keepalive passes by hand. Checks: smb1: needs smb0:'s share open first; both
   shares list their own folders, with handles on each read in turn (every request carries its own
   tree id); ECHO on smb1: says whether it is open; a share the server refuses leaves smb0: as it was;
   CLOSESHARE on smb1: ends its handles and directories alone; a lost session comes back with both
   shares; OPENSHARE, LOGOFF and an async open on smb0: forget smb1: until the menu opens it again.
   The second share must hold EMBER/ (and no DVD/), the first DVD/ (and no EMBER/).
   Built with AddressSanitizer: the leak check at exit fails the run if a handle or listing is left.
   Built and run by run.sh: twoshares ip port user password share share1 */
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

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

static iop_file_t unit0 = {0}, unit1 = {0};

static int logon(const char *ip, int port, const char *user, const char *pw)
{
    smbLogOn_in_t l;

    memset(&l, 0, sizeof(l));
    strcpy(l.serverIP, ip);
    l.serverPort = port;
    strcpy(l.User, user);
    l.PasswordType = PLAINTEXT_PASSWORD;
    strcpy(l.Password, pw);
    return OPS->devctl(&unit0, "", SMB_DEVCTL_LOGON, &l, sizeof(l), NULL, 0);
}

static int openshare(iop_file_t *on, const char *name)
{
    smbOpenShare_in_t o;

    memset(&o, 0, sizeof(o));
    strcpy(o.ShareName, name);
    o.PasswordType = NO_PASSWORD;
    return OPS->devctl(on, "", SMB_DEVCTL_OPENSHARE, &o, sizeof(o), NULL, 0);
}

static int echo(iop_file_t *on)
{
    return OPS->devctl(on, "", SMB_DEVCTL_ECHO, NULL, 0, NULL, 0);
}

// The folder `name` is in the root of the unit's share, as a directory: 1 if it is, 0 if a listing
// that ran to its end has no such folder, -1 if the share could not be listed to its end.
static int has_dir(int unit, const char *name)
{
    iop_file_t d = {0};
    iox_dirent_t de;
    int found = 0, r;

    d.unit = unit;
    if (OPS->dopen(&d, "\\") != 0)
        return -1;
    while ((r = OPS->dread(&d, &de)) > 0)
        found |= !strcmp(de.name, name) && (de.stat.mode & FIO_S_IFDIR);
    OPS->dclose(&d);
    return r < 0 ? -1 : found;
}

static void tick(void)
{
    smb2man_keepalive_alarm(NULL);
    smb2man_keepalive_pass();
}

int main(int argc, char **argv)
{
    if (argc < 7) {
        fprintf(stderr, "usage: twoshares ip port user password share share1\n");
        return 2;
    }
    const char *ip = argv[1], *user = argv[3], *pw = argv[4], *share = argv[5], *share1 = argv[6];
    int port = atoi(argv[2]);
    iop_file_t a = {0}, b = {0}, d = {0};
    iox_dirent_t de;
    iox_stat_t st;
    char buf[64];
    int i;

    signal(SIGPIPE, SIG_IGN); // a request on the cut session must fail, not end the run
    unit1.unit = 1;
    CHECK(smb2man_start(0, NULL) == 0, "module start");
    CHECK(logon(ip, port, user, pw) == 0, "logon");
    CHECK(openshare(&unit1, share1) == -ENODEV, "smb1: does not open before smb0:'s share");
    CHECK(echo(&unit1) == -ENODEV, "echo on smb1: with nothing open");
    CHECK(openshare(&unit0, share) == 0, "open %s on smb0:", share);
    d.unit = 1;
    CHECK(OPS->dopen(&d, "\\") == -ENODEV, "smb1: has no share yet: -ENODEV");
    CHECK(openshare(&unit1, share1) == 0, "open %s on smb1:", share1);
    CHECK(echo(&unit1) == 0 && echo(&unit0) == 0, "echo on both");
    CHECK(tree0 != tree1, "two tree ids (0x%x, 0x%x)", tree0, tree1);

    CHECK(has_dir(0, "DVD") == 1 && has_dir(0, "EMBER") == 0, "smb0: lists %s: DVD, no EMBER", share);
    CHECK(has_dir(1, "EMBER") == 1 && has_dir(1, "DVD") == 0, "smb1: lists %s: EMBER, no DVD", share1);
    st.mode = 0;
    a.unit = 1;
    CHECK(OPS->getstat(&a, "EMBER/games", &st) == 0 && (st.mode & FIO_S_IFDIR), "getstat smb1:EMBER/games");
    CHECK(OPS->getstat(&unit0, "EMBER/games", &st) < 0, "smb0:EMBER/games is not there");

    // A handle on each share, used in turn: each request names its own tree.
    memset(&a, 0, sizeof(a));
    a.unit = 1;
    b.unit = 0;
    CHECK(OPS->open(&a, "TWOSHARES.TMP", FIO_O_RDWR | FIO_O_CREAT | FIO_O_TRUNC, 0644) >= 0, "create smb1:TWOSHARES.TMP");
    CHECK(OPS->open(&b, "TWOSHARES.TMP", FIO_O_RDWR | FIO_O_CREAT | FIO_O_TRUNC, 0644) >= 0, "create smb0:TWOSHARES.TMP");
    CHECK(OPS->write(&a, "share one", 9) == 9, "write smb1:");
    CHECK(OPS->write(&b, "share zero", 10) == 10, "write smb0:");
    CHECK(OPS->lseek(&a, 0, SEEK_SET) == 0 && OPS->lseek(&b, 0, SEEK_END) == 10, "seek both (SEEK_END asks the server)");
    memset(buf, 0, sizeof(buf));
    CHECK(OPS->read(&a, buf, sizeof(buf)) == 9 && !memcmp(buf, "share one", 9), "read back smb1:'s file");
    OPS->close(&a);
    OPS->close(&b);
    memset(&a, 0, sizeof(a));
    a.unit = 1;
    CHECK(OPS->open(&a, "TWOSHARES.TMP", FIO_O_RDONLY, 0) >= 0 && OPS->lseek(&a, 0, SEEK_END) == 9, "smb1:'s file has smb1:'s 9 bytes");
    OPS->close(&a);
    CHECK(OPS->rename(&unit1, "TWOSHARES.TMP", "TWOSHARES2.TMP") == 0, "rename on smb1:");
    CHECK(OPS->getstat(&unit0, "TWOSHARES.TMP", &st) == 0 && st.size == 10, "smb0:'s file kept its name and size");
    CHECK(OPS->remove(&unit1, "TWOSHARES2.TMP") == 0 && OPS->remove(&unit0, "TWOSHARES.TMP") == 0, "remove both");
    CHECK(OPS->mkdir(&unit1, "TWOSHARES.DIR", 0) == 0 && has_dir(1, "TWOSHARES.DIR") == 1 && has_dir(0, "TWOSHARES.DIR") == 0,
          "mkdir on smb1: makes it there only");
    CHECK(OPS->rmdir(&unit1, "TWOSHARES.DIR") == 0, "rmdir on smb1:");

    // CLOSESHARE on smb1: ends its handles and listings, and nothing of smb0:'s.
    memset(&a, 0, sizeof(a));
    a.unit = 1;
    memset(&b, 0, sizeof(b));
    memset(&d, 0, sizeof(d));
    d.unit = 1;
    CHECK(OPS->open(&a, "EMBER\\ember.elf", FIO_O_RDONLY, 0) >= 0, "open smb1:EMBER\\ember.elf");
    CHECK(OPS->dopen(&b, "DVD") == 0, "dopen smb0:DVD");
    CHECK(OPS->dopen(&d, "EMBER") == 0, "dopen smb1:EMBER");
    CHECK(OPS->devctl(&unit1, "", SMB_DEVCTL_CLOSESHARE, NULL, 0, NULL, 0) == 0, "closeshare smb1:");
    CHECK(OPS->read(&a, buf, 4) == -EBADF, "smb1:'s open file is gone");
    CHECK(OPS->dread(&d, &de) == -EBADF, "smb1:'s listing is gone");
    CHECK(OPS->dread(&b, &de) > 0, "smb0:'s listing goes on");
    OPS->close(&a);
    OPS->dclose(&d);
    OPS->dclose(&b);
    CHECK(echo(&unit1) == -ENODEV && echo(&unit0) == 0, "echo: smb1: closed, smb0: open");
    CHECK(has_dir(1, "EMBER") == -1, "smb1: lists nothing");
    tick();
    tick();
    CHECK(!share1_open, "the keepalive does not open a share the menu closed");

    // A share the server refuses: smb1: stays closed, smb0: works.
    CHECK(openshare(&unit1, "NoSuchShare") < 0, "smb1: refuses a share that is not there");
    CHECK(echo(&unit1) == -ENODEV && has_dir(0, "DVD") == 1, "smb0: unchanged");

    // A lost session: the keepalive builds it again, with both shares.
    CHECK(openshare(&unit1, share1) == 0, "open %s on smb1: again", share1);
    memset(&a, 0, sizeof(a));
    a.unit = 1;
    CHECK(OPS->open(&a, "EMBER\\ember.elf", FIO_O_RDONLY, 0) >= 0, "open smb1:EMBER\\ember.elf");
    shutdown(smb2->fd, SHUT_RDWR);
    last_use_tick = keepalive_ticks - 2;
    CHECK(OPS->read(&a, buf, 4) < 0, "a read on the cut session fails");
    CHECK(echo(&unit1) == -ENODEV && echo(&unit0) == -EIO, "echo: smb1: closed, smb0: lost");
    for (i = 0; i < 3 && !(smb2 != NULL && share_open); i++)
        tick();
    CHECK(smb2 != NULL && share_open && share1_open, "the reconnect opens both shares");
    CHECK(echo(&unit1) == 0 && has_dir(1, "EMBER") == 1 && has_dir(0, "DVD") == 1, "both list again");
    CHECK(OPS->read(&a, buf, 4) == -EBADF, "the old handle stays gone");
    OPS->close(&a);

    // OPENSHARE on smb0: starts over: smb1: is closed until the menu opens it again.
    CHECK(openshare(&unit0, share) == 0 && !share1_open && conn_share1[0] == '\0', "OPENSHARE on smb0: closes smb1:");
    CHECK(openshare(&unit1, share1) == 0, "open %s on smb1:", share1);

    // An async open on smb0: does too.
    smbOpenShare_in_t o;
    memset(&o, 0, sizeof(o));
    strcpy(o.ShareName, share);
    CHECK(OPS->devctl(&unit0, "", SMB2_DEVCTL_OPENSHARE_ASYNC, &o, sizeof(o), NULL, 0) == 0, "async open of smb0:");
    smb2man_keepalive_pass();
    CHECK(OPS->devctl(&unit0, "", SMB2_DEVCTL_CONNECTSTATE, NULL, 0, NULL, 0) == 0 && !share1_open, "async open done, smb1: closed");
    CHECK(openshare(&unit1, share1) == 0, "open %s on smb1:", share1);

    // LOGOFF ends both.
    memset(&a, 0, sizeof(a));
    a.unit = 1;
    CHECK(OPS->open(&a, "EMBER\\ember.elf", FIO_O_RDONLY, 0) >= 0, "open smb1:EMBER\\ember.elf");
    CHECK(OPS->devctl(&unit0, "", SMB_DEVCTL_LOGOFF, NULL, 0, NULL, 0) == 0, "logoff");
    CHECK(OPS->read(&a, buf, 4) == -EBADF && echo(&unit1) == -ENODEV, "smb1: is gone with the session");
    OPS->close(&a);
    CHECK(openshare(&unit1, share1) == -ENODEV, "and does not open without smb0:");

    printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails ? 1 : 0;
}
