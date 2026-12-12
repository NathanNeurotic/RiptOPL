#ifndef __MCFILE_H
#define __MCFILE_H

/*
  Memory-card file writes, shared by every place RiptOPL writes a small file onto mc0:/mc1:
  (POPStarter's UDPFS config, Save Diagnostics, the File Manager's copy).

  mcman answers to two spellings of one file, "mc0:/DIR/F" and "mc0:DIR/F", and on some cards and console
  revisions only one of them opens for writing. It also does not honour O_EXCL reliably, and a slot with no
  card can fail with an errno other than ENOENT. These helpers hide all three.
  Paths that are not memory-card paths pass through unchanged.
*/

#ifdef __cplusplus
extern "C" {
#endif

// 1 for "mc0:..." / "mc1:...".
int mcfIsCardPath(const char *path);
// The card slot a card path names (0 or 1), -1 for any other path.
int mcfPort(const char *path);
// 1 when a card is in that slot and its root lists.
int mcfCardPresent(int port);
// The other spelling of a card path ("mc0:/A" <-> "mc0:A"). 0 when there is none or it does not fit.
int mcfOtherForm(const char *path, char *out, int outSize);
// 1 = the file is there (either spelling), 0 = confirmed absent, -1 = the card would not say.
int mcfExists(const char *path);
// open() for writing, trying both spellings of a card path, a few times. The spelling that opened goes to
// opened (when given) so later checks use the same one. Returns the fd or -1.
int mcfOpenWrite(const char *path, int flags, char *opened, int openedSize);
// Write all len bytes, looping over short writes. Never issues a zero-length write. 1 on success.
int mcfWriteAll(int fd, const void *buf, int len);
// mkdir that is happy when the folder is already there (checked by listing it, not by errno).
int mcfEnsureDir(const char *path);

// Replace a small file, keeping the old one if the new write fails:
//   mcf_backup_t b; mcfBackup(&b, path); if (!b.usable) return error; ...write path...; mcfFinish(&b, ok);
// mcfFinish(.., 0) puts the old bytes back (or removes the new file when there was none).
typedef struct
{
    char path[256];
    void *data;
    int size;   // -1: there was no old file
    int usable; // 0: do not open for writing, the old file could not be backed up
} mcf_backup_t;
void mcfBackup(mcf_backup_t *b, const char *path);
void mcfFinish(mcf_backup_t *b, int ok);

// Write buf as the whole of path (both spellings tried), keeping the old file on failure.
//   0 = written, -3 = could not be written.
int mcfReplaceFile(const char *path, const void *buf, int len);

#ifdef __cplusplus
}
#endif

#endif
