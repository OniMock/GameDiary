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

static void tracker_log(const char *msg) {
    sceIoMkdir("ms0:/PSP", 0777);
    sceIoMkdir("ms0:/PSP/COMMON", 0777);
    sceIoMkdir("ms0:/PSP/COMMON/GameDiary", 0777);
    SceUID fd = sceIoOpen("ms0:/PSP/COMMON/GameDiary/tracker.log", PSP_O_WRONLY | PSP_O_CREAT | PSP_O_APPEND, 0777);
    if (fd >= 0) {
        sceIoWrite(fd, msg, strlen(msg));
        sceIoClose(fd);
    }
}

static int tracker_thread_entry(SceSize args, void *argp) {
    (void)args;
    (void)argp;

    tracker_log("[GameDiaryPPSSPP] Thread entered. Waiting for VFS mount...\n");

    // Small delay to ensure host filesystem mounting is stable
    sceKernelDelayThread(300000); // 300ms

    // Poll for game detection (up to 3 seconds)
    DetectedGameInfo info;
    int detected = 0;
    int ambiguous_reported = 0;
    for (int i = 0; i < 30 && g_running; i++) {
        memset(&info, 0, sizeof(info));
        int res = game_detector_identify_from_file(NULL, &info);
        if (info.is_ambiguous) {
            if (!ambiguous_reported) {
                tracker_log("[GameDiaryPPSSPP] Ambiguous homebrew candidates detected. Identification aborted to prevent database pollution.\n");
                ppsspp_send_debug_output("[GameDiaryPPSSPP] Ambiguous homebrew candidates detected. Identification aborted.\n", 83);
                ambiguous_reported = 1;
            }
            break;
        }
        if (res == GDIARY_OK && info.is_identified) {
            detected = 1;
            char msg[256];
            snprintf(msg, sizeof(msg), "[GameDiaryPPSSPP] Detected game: id=%s title='%s' path=%s hb=%d uid=0x%08X\n",
                     info.game_id, info.game_title, info.found_pbp_path, info.is_homebrew, (unsigned int)info.game_uid);
            tracker_log(msg);
            break;
        }
        sceKernelDelayThread(100000); // 100ms
    }

    if (!detected) {
        tracker_log("[GameDiaryPPSSPP] No game or homebrew detected. Tracker idle.\n");
        ppsspp_send_debug_output("[GameDiaryPPSSPP] No game or homebrew detected. Tracker idle.\n", 61);
        while (g_running) {
            sceKernelDelayThread(1000000);
        }
        return 0;
    }

    // Self-exclusion: Don't track GameDiary itself to avoid database pollution
    if (strcmp(info.game_id, GDIARY_SELF_ID) == 0 || strstr(info.game_id, "GAMEDIARY")) {
        tracker_log("[GameDiaryPPSSPP] Self-exclusion triggered. Skipping tracker.\n");
        ppsspp_send_debug_output("[GameDiaryPPSSPP] Self-detected GameDiary, skipping tracker.\n", 60);
        while (g_running) {
            sceKernelDelayThread(1000000);
        }
        return 0;
    }

    // Initialize production tracker core
    tracker_log("[GameDiaryPPSSPP] Initializing tracker_core...\n");
    tracker_core_init(&g_tracker, "ms0:/PSP/COMMON/GameDiary/db", "ms0:/PSP/COMMON/GameDiary/db/journals");
    tracker_log("[GameDiaryPPSSPP] tracker_core initialized successfully.\n");

    int tick_count = 0;
    // Main tracking loop (1.0s ticks)
    while (g_running) {
        sceKernelDelayThread(1000000); // 1.0 second delay
        tracker_core_tick(&g_tracker);
        tick_count++;
        if (tick_count % 5 == 0) {
            char tmsg[128];
            u32 total_mem_s = g_tracker.session_accumulated_credited_s + g_tracker.slice_accumulated_credited_s;
            snprintf(tmsg, sizeof(tmsg), "[GameDiaryPPSSPP] Tick #%d, session_accum=%us (canonical=%us, slice_pending=%us)\n",
                     tick_count, (unsigned int)total_mem_s, (unsigned int)g_tracker.session_total_seconds,
                     (unsigned int)g_tracker.slice_accumulated_credited_s);
            tracker_log(tmsg);
        }
    }

    // Flush and consolidate on exit
    tracker_log("[GameDiaryPPSSPP] Shutting down tracker_core...\n");
    tracker_core_shutdown(&g_tracker);
    tracker_log("[GameDiaryPPSSPP] Shutdown complete.\n");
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
