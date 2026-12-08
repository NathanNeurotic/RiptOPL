/*
  RetroAchievements support inside the running game. See src/ra.c.
*/
#ifndef RA_H
#define RA_H

/* Lab probe ladder, 0 in every real build: how much of our half the
   game gets. See iopmgr.c. */
#ifndef RA_PROBE
#define RA_PROBE 0
#endif

/* Copy the watch list out of the loader config before the game
   overwrites loader memory. Call once during ee_core init. */
void RA_SetupWatchList(void);

/* Bytes of values one snapshot carries, chains included; 0 when the list
   was absent or rejected, so nothing is worth starting the network for. */
int RA_SnapBytes(void);
int RA_PatchesActive(void);

/* Per-frame hook, called from the VBLANK_END interrupt handler. */
void RA_OnVblank(void);

/* Called only after a complete event record has been accepted by the
   VBLANK consumer. The session cookie prevents stale DMA acknowledgements
   from a previous IOP lifetime from releasing a new event queue. */
void RA_AcknowledgeEvent(unsigned int seq, unsigned int session);
void RA_ResetEventAck(void);
unsigned int RA_EventSessionToken(void);
int RA_EventSessionValid(unsigned int session);

#endif
