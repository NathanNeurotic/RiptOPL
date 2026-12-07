/*
  RA: low-level SMAP driver APIs exported by the smap-ingame driver.

  Indexes 4..7 in the driver's export table (modules/network/smap-ingame/exports.tab):
  0 = _start, 1..3 = _retonly, 4 = SMAPSendPacket, 5 = SMAPReadNotice,
  6 = SMAPSendPacketRA, 7 = SMAPReadRawFrame.

  Takes a complete Ethernet frame, header included, and its length. A
  mutex inside the driver serializes it with the stack's own sends, so
  any thread may call it.
*/

#ifndef __SMAP_TX_H__
#define __SMAP_TX_H__

#define smap_driver_IMPORTS_start DECLARE_IMPORT_TABLE(smap_driver, 1, 1)
#define smap_driver_IMPORTS_end   END_IMPORT_TABLE

int SMAPSendPacket(const void *data, unsigned int length);
#define I_SMAPSendPacket DECLARE_IMPORT(4, SMAPSendPacket)
/* While the game streams its disc over SMB or HTTP the driver owns RX:
   it copies one waiting RA datagram (UDP to port 18195) aside, and this
   hands it out once, after the sender's 4-byte IPv4 address so raudp can
   check who sent it. Returns the total length, or 0. */
int SMAPReadNotice(void *out, unsigned int capacity);
#define I_SMAPReadNotice DECLARE_IMPORT(5, SMAPReadNotice)
/* Non-blocking PIO-only transmit for RA telemetry (0% DEV9 DMA). */
int SMAPSendPacketRA(const void *data, unsigned int length);
#define I_SMAPSendPacketRA DECLARE_IMPORT(6, SMAPSendPacketRA)
/* Thread-only raw RX for non-streaming media; >0 copied, -1 dropped, 0 idle. */
int SMAPReadRawFrame(void *out, unsigned int capacity);
#define I_SMAPReadRawFrame DECLARE_IMPORT(7, SMAPReadRawFrame)

#endif /* __SMAP_TX_H__ */
