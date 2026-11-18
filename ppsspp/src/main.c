/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Proof of Concept Main Entry Point
 * -------------------------------------------------------------
 */

#include <pspkernel.h>
#include <stdio.h>
#include <string.h>

#include "poc_tests.h"
#include "ppsspp_emu_api.h"

// PSP Module Info: Name, Attributes (0 = User Mode), Major Version, Minor Version
PSP_MODULE_INFO("GameDiaryPPSSPP", 0, 1, 0);
PSP_NO_CREATE_MAIN_THREAD();

static SceUID g_thid = -1;
static volatile int g_running = 1;

static int poc_thread_entry(SceSize args, void *argp) {
    (void)args;
    (void)argp;

    // Small delay to ensure host filesystem mounting is stable
    sceKernelDelayThread(100000); // 100ms

    // Run reproducible validation test suite
    poc_run_all_tests();

    // Heartbeat monitoring loop (simulates live tracker behavior)
    while (g_running) {
        sceKernelDelayThread(1000000); // 1.0 second delay
    }

    return 0;
}

int module_start(SceSize args, void *argp) {
    (void)args;
    (void)argp;

    ppsspp_send_debug_output("[GameDiaryPPSSPP] module_start() called\n", 40);

    g_running = 1;

    // Create background worker thread with user priority (0x18) and 64KB stack
    g_thid = sceKernelCreateThread("GameDiaryPocThread", poc_thread_entry, 0x18, 0x10000, 0, NULL);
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
        SceUInt timeout = 500000; // 500ms timeout
        sceKernelWaitThreadEnd(g_thid, &timeout);
        sceKernelDeleteThread(g_thid);
        g_thid = -1;
    }

    return 0;
}
