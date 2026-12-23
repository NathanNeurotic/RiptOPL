// The virtual hard drive file of a Neutrino game (docs/NEUTRINO.md, "Virtual hard drive").
#ifndef DRIVEFILE_H
#define DRIVEFILE_H

// After a failed open(): the file is not there, on a device where it can be made.
bool driveFileMissing(const char *file);
// Makes it, an empty formatted drive of 40 GB. False when that failed or the player stopped it; nothing stays behind.
bool driveFileCreate(const char *file);

#endif
