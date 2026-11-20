/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Production Tracker Main Entry Point
 * -------------------------------------------------------------
 */

#include <pspkernel.h>
#include <stdio.h>
#include <string.h>

#include "common/db_schema.h"
#include "game_detector.h"
#include "ppsspp_emu_api.h"
#include "tracker_core.h"

// PSP Module Info: Name, Attributes (0 = User Mode), Major Version, Minor Version
PSP_MODULE_INFO("GameDiaryPPSSPP", 0, 1, 0);
PSP_NO_CREATE_MAIN_THREAD();

static SceUID g_thid = -1;
static volatile int g_running = 1;
static TrackerCore g_tracker;

static int tracker_thread_entry(SceSize args, void *argp) {
    (void)args;
    (void)argp;

    // Small delay to ensure host filesystem mounting is stable
    sceKernelDelayThread(200000); // 200ms

    // Poll for game detection (up to 3 seconds)
    DetectedGameInfo info;
    int detected = 0;
    for (int i = 0; i < 30 && g_running; i++) {
        if (game_detector_identify_from_file(NULL, &info) == GDIARY_OK && info.is_identified) {
            detected = 1;
            break;
        }
        sceKernelDelayThread(100000); // 100ms
    }

    if (!detected) {
        ppsspp_send_debug_output("[GameDiaryPPSSPP] No game or homebrew detected. Tracker idle.\n", 61);
        while (g_running) {
            sceKernelDelayThread(1000000);
        }
        return 0;
    }

    // Self-exclusion: Don't track GameDiary itself to avoid database pollution
    if (strcmp(info.game_id, GDIARY_SELF_ID) == 0 || strstr(info.game_id, "GAMEDIARY")) {
        ppsspp_send_debug_output("[GameDiaryPPSSPP] Self-detected GameDiary, skipping tracker.\n", 60);
        while (g_running) {
            sceKernelDelayThread(1000000);
        }
        return 0;
    }

    // Initialize production tracker core
    tracker_core_init(&g_tracker, "ms0:/PSP/COMMON/GameDiary/db", "ms0:/PSP/COMMON/GameDiary/db/journals");

    // Main tracking loop (1.0s ticks)
    while (g_running) {
        sceKernelDelayThread(1000000); // 1.0 second delay
        tracker_core_tick(&g_tracker);
    }

    // Flush and consolidate on exit
    tracker_core_shutdown(&g_tracker);
    return 0;
}

int module_start(SceSize args, void *argp) {
    (void)args;
    (void)argp;

    ppsspp_send_debug_output("[GameDiaryPPSSPP] module_start() called\n", 40);

    g_running = 1;

    // Create background worker thread with user priority (0x18) and 64KB stack
    g_thid = sceKernelCreateThread("GameDiaryTrackThread", tracker_thread_entry, 0x18, 0x10000, 0, NULL);
    if (g_thid >= 0) {
        sceKernelStartThread(g_thid, 0, NULL);
    } else {
        ppsspp_send_debug_output("[GameDiaryPPSSPP] Failed to create thread\n", 42);
    }

    return 0;
}

int module_stop(SceSize args, void *argp) {
    (void)args;
    (void)argp;

    ppsspp_send_debug_output("[GameDiaryPPSSPP] module_stop() called\n", 39);

    g_running = 0;

    if (g_thid >= 0) {
        SceUInt timeout = 1000000; // 1.0s timeout
        sceKernelWaitThreadEnd(g_thid, &timeout);
        sceKernelDeleteThread(g_thid);
        g_thid = -1;
    }

    return 0;
}

// Minimal exit handler required by newlib libc when building PRX with -nostartfiles
void _exit(int status) {
    (void)status;
    while (1) {
        sceKernelDelayThread(1000000);
    }
}
