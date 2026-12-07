/* tests/test_fifosafe_all.c — 20/20 Core + All Adversarial Tests σε μία main() */
#define SMAP_FIFOSAFE_HOST_TEST 1
#include "../modules/network/smap-ingame/smap_fifosafe.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

typedef enum { MMIO_EV_FRAME_INC = 1, MMIO_EV_BD_READY = 2, MMIO_EV_TX_GNP_0 = 3 } mmio_ev_t;

typedef struct {
    smap_hw_bd_t tx_bd[SMAP_BD_MAX_ENTRY];
    uint8_t      tx_fifo[SMAP_TX_BUFSIZE];
    uint16_t     txfifo_ctrl;
    uint16_t     txfifo_wr_ptr;
    uint8_t      txfifo_frame_inc;
    uint32_t     emac3_txmode0;
    int          tx_sema;
    int          inject_mid_write_abort;
    int          bytes_written_before_abort;
    mmio_ev_t    ev_log[16];
    int          ev_count;
} mock_hw_t;

static mock_hw_t g_hw;
static smap_fifosafe_t g_st;

void smap_fifosafe_test_mmio_frame_inc(volatile uint8_t *reg) {
    *reg = (uint8_t)(*reg + 1U);
    if (g_hw.ev_count < 16) g_hw.ev_log[g_hw.ev_count++] = MMIO_EV_FRAME_INC;
}

void smap_fifosafe_test_mmio_bd_ready(volatile smap_hw_bd_t *bd, uint16_t ctrl_stat) {
    bd->ctrl_stat = ctrl_stat;
    if (g_hw.ev_count < 16) g_hw.ev_log[g_hw.ev_count++] = MMIO_EV_BD_READY;
}

static void hw_reset(uint16_t wr_ptr) {
    memset(&g_hw, 0, sizeof(g_hw));
    g_hw.tx_sema = 1;
    g_hw.txfifo_wr_ptr = wr_ptr;
    assert(smap_fifosafe_init(&g_st, wr_ptr) == SMAP_FIFO_OK);
}

static int send_packet(const uint8_t *frame, uint16_t len) {
    if (!frame) return SMAP_FIFO_ERR_ARG;
    if (g_hw.tx_sema <= 0) return SMAP_FIFO_ERR_BUSY;
    g_hw.tx_sema--;

    smap_tx_slot_t slot;
    smap_fifo_rc_t rc = smap_fifosafe_reserve(
        &g_st, g_hw.tx_bd, g_hw.txfifo_ctrl, g_hw.emac3_txmode0,
        g_hw.txfifo_wr_ptr, len, &slot);
    if (rc != SMAP_FIFO_OK) {
        g_hw.tx_sema++;
        return smap_fifosafe_to_send_rc(rc);
    }

    rc = smap_fifosafe_mark_write_started(&g_st, &slot);
    if (rc != SMAP_FIFO_OK) {
        g_hw.tx_sema++;
        return smap_fifosafe_to_send_rc(rc);
    }

    /* Εγγραφή στο HW FIFO (το HW αυξάνει το WR_PTR) + mid-write abort injection */
    for (uint16_t i = 0; i < slot.aligned_len; i++) {
        if (g_hw.inject_mid_write_abort && i == (uint16_t)(slot.aligned_len / 2U)) {
            g_hw.bytes_written_before_abort = (int)i;
            smap_fifo_rc_t arc = smap_fifosafe_abort_reserve(&g_st, &slot);
            g_hw.tx_sema++;
            return smap_fifosafe_to_send_rc(arc);
        }
        g_hw.tx_fifo[g_hw.txfifo_wr_ptr & SMAP_FIFOSAFE_TX_MASK] = (i < len) ? frame[i] : 0U;
        g_hw.txfifo_wr_ptr = (uint16_t)((g_hw.txfifo_wr_ptr + 1U) & SMAP_FIFOSAFE_TX_MASK);
    }

    rc = smap_fifosafe_commit(&g_st, g_hw.tx_bd, &g_hw.txfifo_frame_inc, g_hw.txfifo_ctrl, g_hw.txfifo_wr_ptr, &slot);
    if (rc == SMAP_FIFO_OK) {
        /* Σε πραγματικό HW το GNP_0 γίνεται self-clear όταν το αποδεχτεί ο EMAC3 */
        if (g_hw.ev_count < 16) g_hw.ev_log[g_hw.ev_count++] = MMIO_EV_TX_GNP_0;
    }

    g_hw.tx_sema++;
    return smap_fifosafe_to_send_rc(rc);
}

/* --- Core Tests (1-14) --- */
static void test_01_mmio_order_and_base_ptr(void) {
    hw_reset(0);
    uint8_t p[64] = {1};
    assert(send_packet(p, 64) == 1);
    assert(g_hw.tx_bd[0].pointer == 0x1000U);
    assert(g_hw.ev_count == 3);
    assert(g_hw.ev_log[0] == MMIO_EV_FRAME_INC);
    assert(g_hw.ev_log[1] == MMIO_EV_BD_READY);
    assert(g_hw.ev_log[2] == MMIO_EV_TX_GNP_0);
}

static void test_02_hw_owned_bd_on_reserve(void) {
    hw_reset(0);
    g_hw.tx_bd[0].ctrl_stat = SMAP_BD_TX_READY;
    uint8_t p[64] = {1};
    assert(send_packet(p, 64) == SMAP_FIFO_ERR_HW_OWNED);
}

static void test_03_fifo_4096_limit(void) {
    hw_reset(0);
    uint8_t p[1200] = {1};
    assert(send_packet(p, 1200) == 1);
    assert(send_packet(p, 1200) == 1);
    assert(send_packet(p, 1200) == 1);
    assert(send_packet(p, 1200) == SMAP_FIFO_ERR_BUSY);
}

static void test_04_bd_64_limit(void) {
    hw_reset(0);
    uint8_t p[64] = {1};
    for (uint16_t i = 0; i < SMAP_BD_MAX_ENTRY; i++) assert(send_packet(p, 64) == 1);
    assert(send_packet(p, 64) == SMAP_FIFO_ERR_BUSY);
}

static void test_05_reclaim_on_hw_completion(void) {
    hw_reset(0);
    uint8_t p[1200] = {1};
    for (int i = 0; i < 3; i++) assert(send_packet(p, 1200) == 1);
    g_hw.tx_bd[0].ctrl_stat &= (uint16_t)~SMAP_BD_TX_READY;
    assert(send_packet(p, 1200) == 1);
    assert(g_st.tx_bd_tail == 1U);
}

static void test_06_invalid_lengths(void) {
    hw_reset(0);
    uint8_t p[1600] = {1};
    assert(send_packet(p, 0) == SMAP_FIFO_ERR_ARG);
    assert(send_packet(p, 13) == SMAP_FIFO_ERR_ARG);
    assert(send_packet(p, 1515) == SMAP_FIFO_ERR_ARG);
}

static void test_07_fifo_wraparound_and_padding(void) {
    hw_reset(4088U);
    uint8_t p[17];
    for (uint8_t i = 0; i < 17; i++) p[i] = (uint8_t)(0xA0U + i);
    assert(send_packet(p, 17) == 1);
    for (uint16_t i = 0; i < 17; i++)
        assert(g_hw.tx_fifo[(4088U + i) & SMAP_FIFOSAFE_TX_MASK] == p[i]);
    assert(g_hw.tx_fifo[(4088U + 17U) & SMAP_FIFOSAFE_TX_MASK] == 0U);
    assert(g_st.tx_fifo_offset == 12U && g_hw.txfifo_wr_ptr == 12U);
}

static void test_08_abort_clean_before_write(void) {
    hw_reset(0);
    smap_tx_slot_t s;
    assert(smap_fifosafe_reserve(&g_st, g_hw.tx_bd, 0, 0, 0, 64, &s) == SMAP_FIFO_OK);
    assert(smap_fifosafe_abort_reserve(&g_st, &s) == SMAP_FIFO_OK);
    assert(g_st.num_packets_in_tx == 0U && g_st.tx_buf_space_avail == 4096U);
}

static void test_09_dmaen_and_reset_rejected(void) {
    hw_reset(0);
    uint8_t p[64] = {1};
    g_hw.txfifo_ctrl = SMAP_TXFIFO_RESET;
    assert(send_packet(p, 64) == SMAP_FIFO_ERR_CTRL_BUSY);
    g_hw.txfifo_ctrl = SMAP_TXFIFO_DMAEN;
    assert(send_packet(p, 64) == SMAP_FIFO_ERR_CTRL_BUSY);
}

static void test_10_hw_owned_bd_during_commit(void) {
    hw_reset(0);
    smap_tx_slot_t s;
    assert(smap_fifosafe_reserve(&g_st, g_hw.tx_bd, 0, 0, 0, 64, &s) == SMAP_FIFO_OK);
    assert(smap_fifosafe_mark_write_started(&g_st, &s) == SMAP_FIFO_OK);
    g_hw.tx_bd[0].ctrl_stat = SMAP_BD_TX_READY;
    g_hw.txfifo_wr_ptr = 64;
    assert(smap_fifosafe_commit(&g_st, g_hw.tx_bd, &g_hw.txfifo_frame_inc, g_hw.txfifo_ctrl, g_hw.txfifo_wr_ptr, &s) == SMAP_FIFO_ERR_HW_OWNED);
}

static void test_11_exact_length_required(void) {
    hw_reset(0);
    smap_tx_slot_t s;
    assert(smap_fifosafe_reserve(&g_st, g_hw.tx_bd, 0, 0, 0, 128, &s) == SMAP_FIFO_OK);
    assert(smap_fifosafe_mark_write_started(&g_st, &s) == SMAP_FIFO_OK);
    s.frame_len = 64;
    assert(smap_fifosafe_commit(&g_st, g_hw.tx_bd, &g_hw.txfifo_frame_inc, g_hw.txfifo_ctrl, g_hw.txfifo_wr_ptr, &s) == SMAP_FIFO_ERR_LEN_MISMATCH);
}

static void test_12_corrupted_completion_length(void) {
    hw_reset(0);
    uint8_t p[64] = {1};
    assert(send_packet(p, 64) == 1);
    g_hw.tx_bd[0].ctrl_stat &= (uint16_t)~SMAP_BD_TX_READY;
    g_hw.tx_bd[0].length = 4000U;
    assert(smap_fifosafe_reclaim(&g_st, g_hw.tx_bd) == 0U && g_st.hw_fault_latched == 1U);
}

static void test_13_reinit_epoch_invalidates_stale(void) {
    hw_reset(0);
    smap_tx_slot_t old_s, new_s;
    assert(smap_fifosafe_reserve(&g_st, g_hw.tx_bd, 0, 0, 0, 64, &old_s) == SMAP_FIFO_OK);
    assert(smap_fifosafe_init(&g_st, 0) == SMAP_FIFO_OK);
    assert(smap_fifosafe_reserve(&g_st, g_hw.tx_bd, 0, 0, 0, 64, &new_s) == SMAP_FIFO_OK);
    assert(smap_fifosafe_mark_write_started(&g_st, &old_s) == SMAP_FIFO_ERR_STALE_SLOT);
}

static void test_14_mid_write_partial_abort_rejected(void) {
    hw_reset(0);
    uint8_t p[64] = {0x55};
    g_hw.inject_mid_write_abort = 1;
    assert(send_packet(p, 64) == SMAP_FIFO_ERR_DIRTY_ABORT);
    assert(g_hw.bytes_written_before_abort == 32); /* Πραγματικό mid-write */
    assert(g_st.hw_fault_latched == 1U);
}

/* --- 6 Νέα Adversarial Tests (15-20) --- */
static void test_15_adv_reject_when_gnp0_active(void) {
    hw_reset(0);
    uint8_t p[64] = {1};
    g_hw.emac3_txmode0 = SMAP_E3_TX_GNP_0;
    assert(send_packet(p, 64) == SMAP_FIFO_ERR_CTRL_BUSY);
}

static void test_16_adv_reject_commit_without_write(void) {
    hw_reset(0);
    smap_tx_slot_t s;
    assert(smap_fifosafe_reserve(&g_st, g_hw.tx_bd, 0, 0, 0, 64, &s) == SMAP_FIFO_OK);
    assert(smap_fifosafe_commit(&g_st, g_hw.tx_bd, &g_hw.txfifo_frame_inc, g_hw.txfifo_ctrl, g_hw.txfifo_wr_ptr, &s)
           == SMAP_FIFO_ERR_NOT_WRITTEN);
}

static void test_17_adv_detect_hw_wr_ptr_mismatch(void) {
    hw_reset(0);
    uint8_t p[64] = {1};
    g_hw.txfifo_wr_ptr = 0x0080U; /* HW desync vs SW=0x0000 */
    assert(send_packet(p, 64) == SMAP_FIFO_ERR_PTR_MISMATCH);
    assert(g_st.hw_fault_latched == 1U);
}

static void test_18_adv_init_rejects_4096_and_unaligned(void) {
    smap_fifosafe_t st;
    assert(smap_fifosafe_init(&st, 4096U) == SMAP_FIFO_ERR_UNALIGNED);
    assert(st.hw_fault_latched == 1U);
    assert(smap_fifosafe_init(&st, 3U) == SMAP_FIFO_ERR_UNALIGNED);
    assert(st.hw_fault_latched == 1U);
}

static void test_19_adv_mark_write_rejected_when_fault_latched(void) {
    hw_reset(0);
    smap_tx_slot_t s;
    assert(smap_fifosafe_reserve(&g_st, g_hw.tx_bd, 0, 0, 0, 64, &s) == SMAP_FIFO_OK);
    g_st.hw_fault_latched = 1U;
    assert(smap_fifosafe_mark_write_started(&g_st, &s) == SMAP_FIFO_ERR_HW_FAULT);
}

static void test_20_adv_single_reservation_blocks_second_reserve(void) {
    hw_reset(0);
    smap_tx_slot_t s0, s1;
    assert(smap_fifosafe_reserve(&g_st, g_hw.tx_bd, 0, 0, 0, 64, &s0) == SMAP_FIFO_OK);
    /* Δεύτερο reserve πριν ολοκληρωθεί το 1ο -> αδύνατο */
    assert(smap_fifosafe_reserve(&g_st, g_hw.tx_bd, 0, 0, 64, 64, &s1) == SMAP_FIFO_ERR_BUSY);
}

/* Adversarial #21: Commit απορρίπτεται με άγραφο ή μισογραμμένο payload (WR_PTR check) */
static void test_21_adv_commit_rejects_unwritten_or_half_written_payload(void) {
    hw_reset(0);
    smap_tx_slot_t s;
    assert(smap_fifosafe_reserve(&g_st, g_hw.tx_bd, 0, 0, 0, 64, &s) == SMAP_FIFO_OK);
    assert(smap_fifosafe_mark_write_started(&g_st, &s) == SMAP_FIFO_OK);

    /* 0 bytes written -> WR_PTR=0 != expected 64 */
    assert(smap_fifosafe_commit(&g_st, g_hw.tx_bd, &g_hw.txfifo_frame_inc, 0, 0, &s)
           == SMAP_FIFO_ERR_PTR_MISMATCH);
    assert(g_st.hw_fault_latched == 1U);

    /* Half-written (32/64 bytes) -> WR_PTR=32 != expected 64 */
    hw_reset(0);
    assert(smap_fifosafe_reserve(&g_st, g_hw.tx_bd, 0, 0, 0, 64, &s) == SMAP_FIFO_OK);
    assert(smap_fifosafe_mark_write_started(&g_st, &s) == SMAP_FIFO_OK);
    assert(smap_fifosafe_commit(&g_st, g_hw.tx_bd, &g_hw.txfifo_frame_inc, 0, 32, &s)
           == SMAP_FIFO_ERR_PTR_MISMATCH);
    assert(g_st.hw_fault_latched == 1U);
}

/* Adversarial #22: Commit απορρίπτεται αν ενεργοποιήθηκε RESET μετά το reserve */
static void test_22_adv_commit_rejects_reset_activated_after_reserve(void) {
    hw_reset(0);
    smap_tx_slot_t s;
    assert(smap_fifosafe_reserve(&g_st, g_hw.tx_bd, 0, 0, 0, 64, &s) == SMAP_FIFO_OK);
    assert(smap_fifosafe_mark_write_started(&g_st, &s) == SMAP_FIFO_OK);

    /* Ολοκληρώθηκε το WR_PTR=64, αλλά ενεργοποιήθηκε SMAP_TXFIFO_RESET */
    assert(smap_fifosafe_commit(&g_st, g_hw.tx_bd, &g_hw.txfifo_frame_inc,
                                SMAP_TXFIFO_RESET, 64, &s) == SMAP_FIFO_ERR_CTRL_BUSY);
    assert(g_st.hw_fault_latched == 1U);
}

/* Adversarial #23: mark_write_started επαληθεύει όλα τα πεδία του slot */
static void test_23_adv_mark_write_validates_all_slot_fields(void) {
    hw_reset(0);
    smap_tx_slot_t s, bad;
    assert(smap_fifosafe_reserve(&g_st, g_hw.tx_bd, 0, 0, 0, 64, &s) == SMAP_FIFO_OK);

    bad = s; bad.frame_len = 32;
    assert(smap_fifosafe_mark_write_started(&g_st, &bad) == SMAP_FIFO_ERR_LEN_MISMATCH);

    bad = s; bad.hw_pointer = 0x1004U;
    assert(smap_fifosafe_mark_write_started(&g_st, &bad) == SMAP_FIFO_ERR_UNALIGNED);

    assert(smap_fifosafe_mark_write_started(&g_st, &s) == SMAP_FIFO_OK);
}

int main(void) {
    test_01_mmio_order_and_base_ptr();
    test_02_hw_owned_bd_on_reserve();
    test_03_fifo_4096_limit();
    test_04_bd_64_limit();
    test_05_reclaim_on_hw_completion();
    test_06_invalid_lengths();
    test_07_fifo_wraparound_and_padding();
    test_08_abort_clean_before_write();
    test_09_dmaen_and_reset_rejected();
    test_10_hw_owned_bd_during_commit();
    test_11_exact_length_required();
    test_12_corrupted_completion_length();
    test_13_reinit_epoch_invalidates_stale();
    test_14_mid_write_partial_abort_rejected();
    test_15_adv_reject_when_gnp0_active();
    test_16_adv_reject_commit_without_write();
    test_17_adv_detect_hw_wr_ptr_mismatch();
    test_18_adv_init_rejects_4096_and_unaligned();
    test_19_adv_mark_write_rejected_when_fault_latched();
    test_20_adv_single_reservation_blocks_second_reserve();

    test_21_adv_commit_rejects_unwritten_or_half_written_payload();
    test_22_adv_commit_rejects_reset_activated_after_reserve();
    test_23_adv_mark_write_validates_all_slot_fields();
    printf("[PASS] 23/23 FIFOSAFE single-reservation tests passed (sizeof=%zu bytes).\n",
           sizeof(smap_fifosafe_t));
    return 0;
}
