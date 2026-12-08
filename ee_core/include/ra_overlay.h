/*
  RetroAchievements in-game event handling and optional achievement card;
  see src/ra_overlay.c.
*/
#ifndef RA_OVERLAY_H
#define RA_OVERLAY_H

/* Where raudp DMAs events to (struct ra_event, 128 bytes, aligned to 64).
   iopmgr.c passes this address to the module. Without an explicitly reserved
   card packet, the default path only acknowledges events and handles reset. */
void *RA_OverlayEventBuffer(void);
void RA_OverlaySetPacketBuffer(void *buffer);
void *RA_PulseEventBuffer(void);
void RA_EventOnVblank(unsigned int frames); /* non-rendering default event consumer */
void RA_PulseOnVblank(unsigned int frames); /* experimental-card fallback only */
void RA_PulseStart(unsigned int frames);    /* a card this display cannot take */

/* Per-frame hook, called from RA_OnVblank() with the frame counter that
   ra.c keeps. Uses the non-rendering event path by default; the experimental
   card IMAGE DMA and its pulse fallback require explicit user opt-in. */
void RA_OverlayOnVblank(unsigned int frames);

#endif
