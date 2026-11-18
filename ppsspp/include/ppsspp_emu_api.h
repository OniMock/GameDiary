#ifndef _PPSSPP_EMU_API_H_
#define _PPSSPP_EMU_API_H_

/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP
 *  PPSSPP Emulator HLE Device Control Definitions
 * -------------------------------------------------------------
 */

#include <psptypes.h>
#include <pspiofilemgr.h>

/**
 * @brief PPSSPP custom commands for "emulator:" and "kemulator:" devctl.
 * Verified against PPSSPP Core/HLE/sceIo.cpp.
 */
enum EmulatorDevctlCommand {
    EMULATOR_DEVCTL__GET_HAS_DISPLAY    = 0x00000001, // Checks if host window/display exists
    EMULATOR_DEVCTL__SEND_OUTPUT         = 0x00000002, // Writes string to emulator console log
    EMULATOR_DEVCTL__IS_EMULATOR         = 0x00000003, // Returns 1 when running inside PPSSPP
    EMULATOR_DEVCTL__VERIFY_STATE        = 0x00000004, // Tests save state buffer integrity
    EMULATOR_DEVCTL__EMIT_SCREENSHOT     = 0x00000020, // Captures host screenshot
    EMULATOR_DEVCTL__TOGGLE_FASTFORWARD  = 0x00000030, // Toggles fast-forward mode
    EMULATOR_DEVCTL__GET_ASPECT_RATIO    = 0x00000031, // Queries host aspect ratio
    EMULATOR_DEVCTL__GET_SCALE           = 0x00000032, // Queries host UI display scale
    EMULATOR_DEVCTL__GET_AXIS            = 0x00000033, // Queries host analog controller axis
    EMULATOR_DEVCTL__GET_VKEY            = 0x00000034  // Queries virtual touch button state
};

/**
 * @brief Checks whether the running environment is PPSSPP.
 * @return 1 if PPSSPP, 0 if physical PSP or unsupported environment.
 */
static inline int ppsspp_is_emulator(void) {
    u32 result = 0;
    int ret = sceIoDevctl("kemulator:", EMULATOR_DEVCTL__IS_EMULATOR, NULL, 0, &result, sizeof(result));
    if (ret == 0 && result == 1) {
        return 1;
    }
    ret = sceIoDevctl("emulator:", EMULATOR_DEVCTL__IS_EMULATOR, NULL, 0, &result, sizeof(result));
    if (ret == 0 && result == 1) {
        return 1;
    }
    return 0;
}

/**
 * @brief Sends a log message to the PPSSPP debug console.
 */
static inline void ppsspp_send_debug_output(const char *msg, int len) {
    if (!msg || len <= 0) return;
    sceIoDevctl("emulator:", EMULATOR_DEVCTL__SEND_OUTPUT, (void *)msg, len, NULL, 0);
}

#endif // _PPSSPP_EMU_API_H_
