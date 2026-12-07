#include "smap_fifosafe.h"
static void fifosafe_zero(void *dst, uint32_t len) {
    volatile uint8_t *p = (volatile uint8_t *)dst;
    uint32_t i;
    for (i = 0U; i < len; i++)
        p[i] = 0U;
}

#ifdef SMAP_FIFOSAFE_HOST_TEST
extern void smap_fifosafe_test_mmio_frame_inc(volatile uint8_t *reg);
extern void smap_fifosafe_test_mmio_bd_ready(volatile smap_hw_bd_t *bd, uint16_t ctrl_stat);
#define SMAP_WRITE_FRAME_INC(reg)    smap_fifosafe_test_mmio_frame_inc(reg)
#define SMAP_WRITE_BD_READY(bd, val) smap_fifosafe_test_mmio_bd_ready(bd, val)
#else
#define SMAP_WRITE_FRAME_INC(reg)    do { *(reg) = 0U; } while (0)
#define SMAP_WRITE_BD_READY(bd, val) do { (bd)->ctrl_stat = (val); } while (0)
#endif

static uint32_t g_fifosafe_epoch = 0U;

static inline uint16_t align4_u16(uint16_t len) {
    return (uint16_t)((len + 3U) & ~3U);
}

static inline int slot_matches_active_identity(const smap_fifosafe_t *st,
                                               const smap_tx_slot_t *slot) {
    return st->res_active != 0U &&
           slot->reset_epoch == st->reset_epoch &&
           slot->generation != 0U &&
           slot->generation == st->res_gen &&
           slot->bd_index == st->res_bd_idx;
}

static inline smap_fifo_rc_t slot_validate_full(const smap_fifosafe_t *st,
                                                const smap_tx_slot_t *slot) {
    if (!slot_matches_active_identity(st, slot))
        return SMAP_FIFO_ERR_STALE_SLOT;

    uint16_t expected_ptr = (uint16_t)(SMAP_TX_BASE + st->res_fifo_offset);
    if ((slot->fifo_offset & 3U) != 0U ||
        (slot->hw_pointer & 3U) != 0U ||
        slot->fifo_offset != st->res_fifo_offset ||
        slot->hw_pointer != expected_ptr) {
        return SMAP_FIFO_ERR_UNALIGNED;
    }

    if (slot->frame_len != st->res_frame_len ||
        slot->aligned_len != st->res_aligned_len) {
        return SMAP_FIFO_ERR_LEN_MISMATCH;
    }

    return SMAP_FIFO_OK;
}

smap_fifo_rc_t smap_fifosafe_init(smap_fifosafe_t *st, uint16_t hw_txfifo_wr_ptr) {
    if (!st)
        return SMAP_FIFO_ERR_ARG;

    fifosafe_zero(st, (uint32_t)sizeof(*st));

    g_fifosafe_epoch++;
    if (g_fifosafe_epoch == 0U)
        g_fifosafe_epoch = 1U;

    st->reset_epoch        = g_fifosafe_epoch;
    st->next_gen           = 1U;
    st->tx_buf_space_avail = SMAP_TX_BUFSIZE;

    if (hw_txfifo_wr_ptr >= SMAP_TX_BUFSIZE || (hw_txfifo_wr_ptr & 3U) != 0U) {
        st->hw_fault_latched = 1U;
        return SMAP_FIFO_ERR_UNALIGNED;
    }

    st->tx_fifo_offset = hw_txfifo_wr_ptr;
    return SMAP_FIFO_OK;
}

uint16_t smap_fifosafe_reclaim(smap_fifosafe_t *st,
                               volatile smap_hw_bd_t *tx_bd_ring) {
    uint16_t reclaimed = 0U;
    if (!st || !tx_bd_ring || st->hw_fault_latched)
        return 0U;

    while (st->num_packets_in_tx > 0U) {
        uint16_t idx = st->tx_bd_tail;

        if (st->res_active && idx == st->res_bd_idx)
            break;

        if (tx_bd_ring[idx].ctrl_stat & SMAP_BD_TX_READY)
            break;

        uint16_t expected_len = st->sub_frame_len[idx];
        uint16_t expected_ptr = (uint16_t)(SMAP_TX_BASE + st->sub_fifo_offset[idx]);

        if (expected_len == 0U ||
            tx_bd_ring[idx].length != expected_len ||
            tx_bd_ring[idx].pointer != expected_ptr) {
            st->hw_fault_latched = 1U;
            break;
        }

        uint16_t aligned = align4_u16(expected_len);
        if ((uint32_t)st->tx_buf_space_avail + aligned > SMAP_TX_BUFSIZE) {
            st->hw_fault_latched = 1U;
            break;
        }

        st->tx_buf_space_avail   = (uint16_t)(st->tx_buf_space_avail + aligned);
        st->num_packets_in_tx--;
        st->sub_frame_len[idx]   = 0U;
        st->sub_fifo_offset[idx] = 0U;
        st->tx_bd_tail = (uint16_t)((idx + 1U) & (SMAP_BD_MAX_ENTRY - 1U));
        reclaimed++;
    }

    return reclaimed;
}

smap_fifo_rc_t smap_fifosafe_reserve(smap_fifosafe_t *st,
                                     volatile smap_hw_bd_t *tx_bd_ring,
                                     uint16_t txfifo_ctrl_reg,
                                     uint32_t emac3_txmode0_reg,
                                     uint16_t hw_txfifo_wr_ptr,
                                     uint16_t frame_len,
                                     smap_tx_slot_t *out_slot) {
    if (!st || !tx_bd_ring || !out_slot)
        return SMAP_FIFO_ERR_ARG;

    if (frame_len < SMAP_FIFOSAFE_ETH_MIN || frame_len > SMAP_FIFOSAFE_ETH_MAX)
        return SMAP_FIFO_ERR_ARG;

    if (st->hw_fault_latched)
        return SMAP_FIFO_ERR_HW_FAULT;

    if (st->res_active)
        return SMAP_FIFO_ERR_BUSY;

    if ((txfifo_ctrl_reg & SMAP_TXFIFO_BLOCK_MASK) != 0U ||
        (emac3_txmode0_reg & SMAP_E3_TX_GNP_0) != 0U) {
        return SMAP_FIFO_ERR_CTRL_BUSY;
    }

    if (hw_txfifo_wr_ptr >= SMAP_TX_BUFSIZE ||
        (hw_txfifo_wr_ptr & 3U) != 0U ||
        hw_txfifo_wr_ptr != st->tx_fifo_offset) {
        st->hw_fault_latched = 1U;
        return SMAP_FIFO_ERR_PTR_MISMATCH;
    }

    smap_fifosafe_reclaim(st, tx_bd_ring);
    if (st->hw_fault_latched)
        return SMAP_FIFO_ERR_HW_FAULT;

    uint16_t aligned = align4_u16(frame_len);
    if (st->num_packets_in_tx >= SMAP_BD_MAX_ENTRY ||
        st->tx_buf_space_avail < aligned) {
        return SMAP_FIFO_ERR_BUSY;
    }

    uint16_t idx = st->tx_bd_head;
    if (st->sub_frame_len[idx] != 0U)
        return SMAP_FIFO_ERR_BUSY;

    if (tx_bd_ring[idx].ctrl_stat & SMAP_BD_TX_READY) {
        st->hw_fault_latched = 1U;
        return SMAP_FIFO_ERR_HW_OWNED;
    }

    uint32_t gen = st->next_gen++;
    if (st->next_gen == 0U)
        st->next_gen = 1U;

    uint16_t off = st->tx_fifo_offset;
    uint16_t hw_ptr = (uint16_t)(SMAP_TX_BASE + off);

    st->res_active        = 1U;
    st->res_write_started = 0U;
    st->res_bd_idx        = idx;
    st->res_fifo_offset   = off;
    st->res_frame_len     = frame_len;
    st->res_aligned_len   = aligned;
    st->res_gen           = gen;

    out_slot->reset_epoch = st->reset_epoch;
    out_slot->generation  = gen;
    out_slot->bd_index    = idx;
    out_slot->fifo_offset = off;
    out_slot->hw_pointer  = hw_ptr;
    out_slot->aligned_len = aligned;
    out_slot->frame_len   = frame_len;

    st->tx_bd_head         = (uint16_t)((idx + 1U) & (SMAP_BD_MAX_ENTRY - 1U));
    st->tx_fifo_offset     = (uint16_t)((off + aligned) & SMAP_FIFOSAFE_TX_MASK);
    st->num_packets_in_tx++;
    st->tx_buf_space_avail = (uint16_t)(st->tx_buf_space_avail - aligned);

    return SMAP_FIFO_OK;
}

smap_fifo_rc_t smap_fifosafe_mark_write_started(smap_fifosafe_t *st,
                                                const smap_tx_slot_t *slot) {
    if (!st || !slot)
        return SMAP_FIFO_ERR_ARG;

    if (st->hw_fault_latched)
        return SMAP_FIFO_ERR_HW_FAULT;

    smap_fifo_rc_t rc = slot_validate_full(st, slot);
    if (rc != SMAP_FIFO_OK)
        return rc;

    st->res_write_started = 1U;
    return SMAP_FIFO_OK;
}

smap_fifo_rc_t smap_fifosafe_commit(smap_fifosafe_t *st,
                                    volatile smap_hw_bd_t *tx_bd_ring,
                                    volatile uint8_t *txfifo_frame_inc_reg,
                                    uint16_t txfifo_ctrl_reg,
                                    uint16_t hw_txfifo_wr_ptr,
                                    const smap_tx_slot_t *slot) {
    if (!st || !tx_bd_ring || !txfifo_frame_inc_reg || !slot)
        return SMAP_FIFO_ERR_ARG;

    if (st->hw_fault_latched)
        return SMAP_FIFO_ERR_HW_FAULT;

    smap_fifo_rc_t rc = slot_validate_full(st, slot);
    if (rc != SMAP_FIFO_OK)
        return rc;

    if (st->res_write_started == 0U)
        return SMAP_FIFO_ERR_NOT_WRITTEN;

    if ((txfifo_ctrl_reg & SMAP_TXFIFO_BLOCK_MASK) != 0U) {
        st->hw_fault_latched = 1U;
        return SMAP_FIFO_ERR_CTRL_BUSY;
    }

    if (hw_txfifo_wr_ptr >= SMAP_TX_BUFSIZE ||
        (hw_txfifo_wr_ptr & 3U) != 0U ||
        hw_txfifo_wr_ptr != st->tx_fifo_offset) {
        st->hw_fault_latched = 1U;
        return SMAP_FIFO_ERR_PTR_MISMATCH;
    }

    uint16_t idx = st->res_bd_idx;
    volatile smap_hw_bd_t *bd = &tx_bd_ring[idx];
    if (bd->ctrl_stat & SMAP_BD_TX_READY) {
        st->hw_fault_latched = 1U;
        return SMAP_FIFO_ERR_HW_OWNED;
    }

    st->sub_frame_len[idx]   = st->res_frame_len;
    st->sub_fifo_offset[idx] = st->res_fifo_offset;

    bd->reserved = 0U;
    bd->length   = st->res_frame_len;
    bd->pointer  = (uint16_t)(SMAP_TX_BASE + st->res_fifo_offset);

    SMAP_WRITE_FRAME_INC(txfifo_frame_inc_reg);
    SMAP_WRITE_BD_READY(bd, (uint16_t)(SMAP_BD_TX_READY | SMAP_BD_TX_GENFCS | SMAP_BD_TX_GENPAD));

    st->res_active        = 0U;
    st->res_write_started = 0U;
    st->res_gen           = 0U;
    return SMAP_FIFO_OK;
}

smap_fifo_rc_t smap_fifosafe_abort_reserve(smap_fifosafe_t *st,
                                           const smap_tx_slot_t *slot) {
    if (!st || !slot)
        return SMAP_FIFO_ERR_ARG;

    smap_fifo_rc_t rc = slot_validate_full(st, slot);
    if (rc != SMAP_FIFO_OK)
        return rc;

    if (st->res_write_started != 0U) {
        st->hw_fault_latched = 1U;
        return SMAP_FIFO_ERR_DIRTY_ABORT;
    }

    st->tx_bd_head         = st->res_bd_idx;
    st->tx_fifo_offset     = st->res_fifo_offset;
    st->num_packets_in_tx--;
    st->tx_buf_space_avail = (uint16_t)(st->tx_buf_space_avail + st->res_aligned_len);
    st->res_active         = 0U;
    st->res_gen            = 0U;
    return SMAP_FIFO_OK;
}
