/*
 * USB tethering (RNDIS host) core for the PS2 IOP.
 * Adapted from nixietab/PS2RNDIS (https://github.com/nixietab/PS2RNDIS).
 */
#ifndef IOP_USBRNDIS_CORE_H
#define IOP_USBRNDIS_CORE_H

#include <tamtypes.h>

#define RNDIS_FRAME_MIN 14
#define RNDIS_FRAME_MAX 1514

/* Core lifecycle and queries */
int rndis_core_start(void);
void rndis_core_stop(void);
int rndis_core_link_up(void);
void rndis_core_get_mac(u8 out[6]);
int rndis_core_wait_link(int timeout_ms);

#ifdef RNDIS_USE_TX_THREAD
void rndis_core_kick_tx(void);
/* Backend TX pull hooks (implemented by the NetMan frontend) */
int rndis_backend_tx_next(void **frame);
void rndis_backend_tx_deq(void);
#else
/* Direct serialized frame TX (used by in-game SMSTCPIP and SMAP frontends) */
int rndis_core_send_frame(const void *hdr, int hdr_len, const void *data, int data_len);
#endif

/* Backend event hooks (implemented by each frontend) */
void rndis_backend_link_changed(int up);
void rndis_backend_rx_frame(const u8 *frame, int len);

#endif
