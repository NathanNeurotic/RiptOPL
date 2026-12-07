#ifndef SMAP_FIFOSAFE_H
#define SMAP_FIFOSAFE_H

#include <stdint.h>

#ifdef SMAP_FIFOSAFE_HOST_TEST
#define SMAP_BD_MAX_ENTRY          64U
#define SMAP_TX_BASE               0x1000U
#define SMAP_TX_BUFSIZE            4096U
#define SMAP_BD_TX_READY           0x8000U
#define SMAP_BD_TX_GENFCS          0x0200U
#define SMAP_BD_TX_GENPAD          0x0100U
#define SMAP_TXFIFO_RESET          0x0001U
#define SMAP_TXFIFO_DMAEN          0x0002U
#define SMAP_E3_TX_GNP_0           0x80000000U
#else
#include <smapregs.h>
#endif

#define SMAP_FIFOSAFE_TX_MASK      (SMAP_TX_BUFSIZE - 1U)
#define SMAP_FIFOSAFE_ETH_MIN      14U
#define SMAP_FIFOSAFE_ETH_MAX      1514U
#define SMAP_TXFIFO_BLOCK_MASK     (SMAP_TXFIFO_DMAEN | SMAP_TXFIFO_RESET)

typedef enum {
    SMAP_FIFO_OK               =   0,
    SMAP_FIFO_ERR_ARG          =  -1,
    SMAP_FIFO_ERR_BUSY         =  -2,
    SMAP_FIFO_ERR_HW_OWNED     =  -3,
    SMAP_FIFO_ERR_CTRL_BUSY    =  -4,
    SMAP_FIFO_ERR_HW_FAULT     =  -5,
    SMAP_FIFO_ERR_UNALIGNED    =  -6,
    SMAP_FIFO_ERR_LEN_MISMATCH =  -7,
    SMAP_FIFO_ERR_STALE_SLOT   =  -8,
    SMAP_FIFO_ERR_DIRTY_ABORT  =  -9,
    SMAP_FIFO_ERR_NOT_WRITTEN  = -10,
    SMAP_FIFO_ERR_PTR_MISMATCH = -11
} smap_fifo_rc_t;

#ifdef SMAP_FIFOSAFE_HOST_TEST
typedef struct {
    uint16_t ctrl_stat;
    uint16_t reserved;
    uint16_t length;
    uint16_t pointer;
} smap_hw_bd_t;
#else
typedef smap_bd_t smap_hw_bd_t;
#endif

typedef struct {
    uint32_t reset_epoch;
    uint32_t next_gen;
    uint16_t tx_bd_head;
    uint16_t tx_bd_tail;
    uint16_t tx_fifo_offset;
    uint16_t num_packets_in_tx;
    uint16_t tx_buf_space_avail;
    uint8_t  hw_fault_latched;

    uint8_t  res_active;
    uint8_t  res_write_started;
    uint16_t res_bd_idx;
    uint16_t res_fifo_offset;
    uint16_t res_frame_len;
    uint16_t res_aligned_len;
    uint32_t res_gen;

    uint16_t sub_frame_len[SMAP_BD_MAX_ENTRY];
    uint16_t sub_fifo_offset[SMAP_BD_MAX_ENTRY];
} smap_fifosafe_t;

typedef struct {
    uint32_t reset_epoch;
    uint32_t generation;
    uint16_t bd_index;
    uint16_t fifo_offset;
    uint16_t hw_pointer;
    uint16_t aligned_len;
    uint16_t frame_len;
} smap_tx_slot_t;

smap_fifo_rc_t smap_fifosafe_init(smap_fifosafe_t *st, uint16_t hw_txfifo_wr_ptr);

uint16_t smap_fifosafe_reclaim(smap_fifosafe_t *st,
                               volatile smap_hw_bd_t *tx_bd_ring);

smap_fifo_rc_t smap_fifosafe_reserve(smap_fifosafe_t *st,
                                     volatile smap_hw_bd_t *tx_bd_ring,
                                     uint16_t txfifo_ctrl_reg,
                                     uint32_t emac3_txmode0_reg,
                                     uint16_t hw_txfifo_wr_ptr,
                                     uint16_t frame_len,
                                     smap_tx_slot_t *out_slot);

smap_fifo_rc_t smap_fifosafe_mark_write_started(smap_fifosafe_t *st,
                                                const smap_tx_slot_t *slot);

smap_fifo_rc_t smap_fifosafe_commit(smap_fifosafe_t *st,
                                    volatile smap_hw_bd_t *tx_bd_ring,
                                    volatile uint8_t *txfifo_frame_inc_reg,
                                    uint16_t txfifo_ctrl_reg,
                                    uint16_t hw_txfifo_wr_ptr,
                                    const smap_tx_slot_t *slot);

smap_fifo_rc_t smap_fifosafe_abort_reserve(smap_fifosafe_t *st,
                                           const smap_tx_slot_t *slot);

static inline int smap_fifosafe_to_send_rc(smap_fifo_rc_t rc) {
    return (rc == SMAP_FIFO_OK) ? 1 : (int)rc;
}

#endif /* SMAP_FIFOSAFE_H */
