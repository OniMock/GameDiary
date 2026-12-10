/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Controller Input Combo Detection
 *
 *  Combination: L + R + SELECT held for 2.0 seconds
 *  Behavior: Release reset, debounce latch, non-interfering peek
 * -------------------------------------------------------------
 */

#ifndef _PPSSPP_INPUT_COMBO_H_
#define _PPSSPP_INPUT_COMBO_H_

#include <psptypes.h>

#define COMBO_MASK       (0x00000100U | 0x00000200U | 0x00000001U) /* PSP_CTRL_LTRIGGER | PSP_CTRL_RTRIGGER | PSP_CTRL_SELECT */
#define COMBO_HOLD_MS    2000U

typedef enum {
    INPUT_COMBO_NONE = 0,
    INPUT_COMBO_TOGGLE
} InputComboEvent;

void input_combo_reset(void);
void input_combo_cancel_hold(void);
int  input_combo_is_holding(void);
int  input_combo_is_combo_pressed(int hotkey_enabled);
#ifdef B7_HOMOLOG_HARNESS
void input_combo_set_homolog_buttons(int active, u32 buttons);
#endif
InputComboEvent input_combo_poll(u32 now_ms, int hotkey_enabled);

/* Temporary Semantica-A diagnostic telemetry (memory-buffered, zero I/O during hold) */
typedef struct {
    u64 now_real_us;
    u64 before_real_us;
    u64 after_real_us;
    u64 host_us;
    u64 emu_us;
    u64 anchor_host_us;
    u64 anchor_real_us;
    u64 ceiling_us;
    u32 speed_milli;
    u32 probe_count;
    int subsecond_capable;
} InputComboDiagClockSnap;

typedef enum {
    INPUT_COMBO_OUTCOME_NONE = 0,
    INPUT_COMBO_OUTCOME_FIRED,
    INPUT_COMBO_OUTCOME_RELEASED,
    INPUT_COMBO_OUTCOME_EMU_REGRESS,
    INPUT_COMBO_OUTCOME_DISABLED
} InputComboDiagOutcome;

typedef struct {
    u32 attempt_id;
    InputComboDiagOutcome outcome;
    u32 start_now_ms;
    u32 fired_now_ms;
    u32 end_now_ms;
    u32 accum_ms;
    u32 remaining_ms;
    u32 down_buttons;
    u32 fired_buttons;
    u32 up_buttons;
    int last_peek_res;
    u32 poll_count;
    u32 max_gap_ms;
    int end_holding;
    int was_fired;
    InputComboDiagClockSnap start_clk;
    InputComboDiagClockSnap fired_clk;
    InputComboDiagClockSnap end_clk;
} InputComboDiagSummary;

void input_combo_diag_record_clock(const InputComboDiagClockSnap *snap);
void input_combo_diag_note_cancel(InputComboDiagOutcome reason, u32 now_ms);
int  input_combo_diag_pop_summary(InputComboDiagSummary *out);

#endif /* _PPSSPP_INPUT_COMBO_H_ */
