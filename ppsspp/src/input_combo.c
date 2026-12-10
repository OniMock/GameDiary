/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Controller Input Combo Detection Implementation
 * -------------------------------------------------------------
 */

#include "input_combo.h"
#ifndef TESTING
#include <pspctrl.h>
#else
#include "mock_pspkernel.h"
#endif
#include <string.h>

static u32 s_hold_start_ms = 0;
static int s_holding = 0;
static int s_fired = 0;

/* Temporary diagnostic state (bounded circular buffer, no malloc, no I/O) */
#define DIAG_RING_CAP 8
static InputComboDiagClockSnap s_cur_clk;
static int s_has_cur_clk = 0;
static u32 s_attempt_seq = 0;
static int s_diag_active = 0;
static InputComboDiagSummary s_active_sum;
static u32 s_last_poll_ms = 0;
static int s_last_peek_res = 0;
static u32 s_last_buttons = 0;
static InputComboDiagSummary s_diag_ring[DIAG_RING_CAP];
static u32 s_ring_head = 0;
static u32 s_ring_tail = 0;

static void diag_push_summary(const InputComboDiagSummary *s) {
    u32 next = (s_ring_head + 1U) % DIAG_RING_CAP;
    if (next == s_ring_tail) {
        s_ring_tail = (s_ring_tail + 1U) % DIAG_RING_CAP; /* overwrite oldest */
    }
    s_diag_ring[s_ring_head] = *s;
    s_ring_head = next;
}

void input_combo_diag_record_clock(const InputComboDiagClockSnap *snap) {
    if (snap) {
        s_cur_clk = *snap;
        s_has_cur_clk = 1;
    }
}

void input_combo_diag_note_cancel(InputComboDiagOutcome reason, u32 now_ms) {
    if (!s_diag_active) return;
    s_active_sum.end_now_ms = now_ms;
    s_active_sum.accum_ms = (now_ms >= s_active_sum.start_now_ms)
                            ? (now_ms - s_active_sum.start_now_ms) : 0U;
    s_active_sum.remaining_ms = (s_active_sum.accum_ms >= COMBO_HOLD_MS)
                                ? 0U : (COMBO_HOLD_MS - s_active_sum.accum_ms);
    if (!s_active_sum.was_fired) {
        s_active_sum.outcome = reason;
    }
    s_active_sum.end_holding = s_holding;
    if (s_has_cur_clk) {
        s_active_sum.end_clk = s_cur_clk;
    }
    diag_push_summary(&s_active_sum);
    s_diag_active = 0;
}

int input_combo_diag_pop_summary(InputComboDiagSummary *out) {
    if (!out || s_ring_head == s_ring_tail) {
        return 0;
    }
    *out = s_diag_ring[s_ring_tail];
    s_ring_tail = (s_ring_tail + 1U) % DIAG_RING_CAP;
    return 1;
}
#ifdef B7_HOMOLOG_HARNESS
static int s_homolog_override = 0;
static u32 s_homolog_buttons = 0;

void input_combo_set_homolog_buttons(int active, u32 buttons) {
    s_homolog_override = active ? 1 : 0;
    s_homolog_buttons = buttons;
}
#endif

void input_combo_reset(void) {
    s_hold_start_ms = 0;
    s_holding = 0;
    s_fired = 0;
}

void input_combo_cancel_hold(void) {
    if (s_holding) {
        s_holding = 0;
        s_hold_start_ms = 0;
        s_fired = 1; /* Require full release before next hold can start */
    } else {
        s_hold_start_ms = 0;
    }
}

static int read_combo_all_down(void) {
    SceCtrlData pad;
    memset(&pad, 0, sizeof(pad));
#ifdef B7_HOMOLOG_HARNESS
    if (s_homolog_override) {
        pad.Buttons = s_homolog_buttons;
        s_last_peek_res = 1;
    } else
#endif
    {
        int res = sceCtrlPeekBufferPositive(&pad, 1);
        s_last_peek_res = res;
        if (res < 0) {
            s_last_buttons = 0;
            return 0;
        }
    }
    s_last_buttons = pad.Buttons;
    return ((pad.Buttons & COMBO_MASK) == COMBO_MASK);
}

int input_combo_is_holding(void) {
    return s_holding && !s_fired;
}

int input_combo_is_combo_pressed(int hotkey_enabled) {
    if (!hotkey_enabled) {
        return 0;
    }
    return read_combo_all_down();
}

InputComboEvent input_combo_poll(u32 now_ms, int hotkey_enabled) {
    if (!hotkey_enabled) {
        if (s_diag_active) {
            s_active_sum.up_buttons = s_last_buttons;
            s_active_sum.last_peek_res = s_last_peek_res;
            input_combo_diag_note_cancel(INPUT_COMBO_OUTCOME_DISABLED, now_ms);
        }
        input_combo_reset();
        return INPUT_COMBO_NONE;
    }

    int all_down = read_combo_all_down();
    if (!all_down) {
        /* Release detected: clear holding flag and debounce latch */
        if (s_diag_active) {
            s_active_sum.up_buttons = s_last_buttons;
            s_active_sum.last_peek_res = s_last_peek_res;
            s_holding = 0;
            input_combo_diag_note_cancel(INPUT_COMBO_OUTCOME_RELEASED, now_ms);
        }
        s_holding = 0;
        s_fired = 0;
        s_hold_start_ms = 0;
        return INPUT_COMBO_NONE;
    }

    /* Debounce / cancelled hold: require full release before starting a new hold */
    if (s_fired) {
        if (s_diag_active) {
            u32 gap = (now_ms >= s_last_poll_ms) ? (now_ms - s_last_poll_ms) : 0U;
            if (gap > s_active_sum.max_gap_ms) s_active_sum.max_gap_ms = gap;
            s_last_poll_ms = now_ms;
            s_active_sum.poll_count++;
        }
        return INPUT_COMBO_NONE;
    }

    /* All combo buttons currently down */
    if (!s_holding) {
        s_holding = 1;
        s_hold_start_ms = now_ms;

        memset(&s_active_sum, 0, sizeof(s_active_sum));
        s_attempt_seq++;
        s_active_sum.attempt_id = s_attempt_seq;
        s_active_sum.outcome = INPUT_COMBO_OUTCOME_NONE;
        s_active_sum.start_now_ms = now_ms;
        s_active_sum.down_buttons = s_last_buttons;
        s_active_sum.last_peek_res = s_last_peek_res;
        s_active_sum.poll_count = 1;
        s_active_sum.max_gap_ms = 0;
        if (s_has_cur_clk) {
            s_active_sum.start_clk = s_cur_clk;
        }
        s_last_poll_ms = now_ms;
        s_diag_active = 1;
        return INPUT_COMBO_NONE;
    }

    if (s_diag_active) {
        u32 gap = (now_ms >= s_last_poll_ms) ? (now_ms - s_last_poll_ms) : 0U;
        if (gap > s_active_sum.max_gap_ms) s_active_sum.max_gap_ms = gap;
        s_last_poll_ms = now_ms;
        s_active_sum.poll_count++;
    }

    /* Check hold duration threshold (2000ms) */
    if ((now_ms - s_hold_start_ms) < COMBO_HOLD_MS) {
        return INPUT_COMBO_NONE;
    }

    /* Hold duration reached: fire toggle event once */
    s_fired = 1;
    if (s_diag_active) {
        s_active_sum.outcome = INPUT_COMBO_OUTCOME_FIRED;
        s_active_sum.was_fired = 1;
        s_active_sum.fired_now_ms = now_ms;
        s_active_sum.fired_buttons = s_last_buttons;
        s_active_sum.last_peek_res = s_last_peek_res;
        if (s_has_cur_clk) {
            s_active_sum.fired_clk = s_cur_clk;
        }
    }
    return INPUT_COMBO_TOGGLE;
}
