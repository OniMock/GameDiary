/**
 * -------------------------------------------------------------
 *  GameDiary
 *  Playtime Tracking System for the PlayStation Portable (PSP)
 *
 *  Developed by OniMock
 *  © 2026 OniMock. All rights reserved.
 * -------------------------------------------------------------
 */

/**
 * @file main.c
 * @brief Main application entry point.
 */

#include "common/common.h"
#include "common/utils.h"
#include "common/storage.h"
#include "app/i18n/i18n.h"
#include "app/config/config.h"
#include "app/render/renderer.h"
#include "app/render/font.h"
#include "app/ui/screen.h"
#include "app/ui/ui_style.h"
#include "app/ui/splash.h"
#include "app/data/data_loader.h"
#include "app/audio/audio_manager.h"
#include <pspkernel.h>
#include <pspctrl.h>
#include "common/debug.h"
#include "app/network/network_manager.h"
#include "app/ui/ui_loading.h"
#include "app/core/worker_thread.h"

PSP_MODULE_INFO("GameDiaryApp", 0, 1, 0);
PSP_MAIN_THREAD_ATTR(PSP_THREAD_ATTR_USER);
PSP_MAIN_THREAD_PRIORITY(0x18);
PSP_MAIN_THREAD_STACK_SIZE_KB(64);

int exit_callback(int arg1, int arg2, void *common) {
    (void)arg1; (void)arg2; (void)common;
    sceKernelExitGame();
    return 0;
}

int callback_thread(SceSize args, void *argp) {
    (void)args; (void)argp;
    int cbid = sceKernelCreateCallback("Exit Callback", exit_callback, NULL);
    sceKernelRegisterExitCallback(cbid);
    sceKernelSleepThreadCB();
    return 0;
}

void setup_callbacks(void) {
    int thid = sceKernelCreateThread("update_thread", callback_thread, 0x11, 0xFA0, 0, 0);
    if (thid >= 0) sceKernelStartThread(thid, 0, 0);
}

int main(int argc, char *argv[]) {
    setup_callbacks();
    debug_init(); // Initialize debugger & create directories

#ifdef GDIARY_PPSSPP_BUILD
    ppsspp_tracker_log("[GameDiaryApp] main() entered on PPSSPP (argc=%d)\n", argc);
#endif

    /* Core Rendering & UI
     * Font data is embedded in the binary via font_*_embed.c — no file I/O needed.
     * Works identically on real PSP and PPSSPP without copying any extra files. */
    renderer_init();

    /* Worker Thread
     * Handles background heavy tasks (config_save, parsing, PNG loading). */
    worker_thread_init();

    /* Storage & Configuration
     * Use argv[0] to determine application root for local config.dat. */
    if (argc > 0 && argv[0]) {
        config_init(argv[0]);
    } else {
        char fallback_path[128];
        snprintf(fallback_path, sizeof(fallback_path), "%s/PSP/GAME/GameDiary/EBOOT.PBP", utils_get_device_prefix());
        config_init(fallback_path);
    }

    /* State Manager */
    ui_style_init();
    screen_manager_set(&g_screen_splash);

    /* Main Loop */
    while (1) {
        if (splash_is_loading()) {
            splash_do_load_tasks();
            continue;
        }

        // Update
        ui_loading_update();
        screen_manager_update(); // Must always run to allow timers to advance
        
        renderer_start_frame();

        // Draw
        screen_manager_draw();
        ui_loading_render(); // Always render last to be on top
        
        renderer_end_frame();
    }

    /* Cleanup */
    worker_thread_shutdown();
    audio_cleanup();
    font_cleanup();
    data_free();

    return 0;
}
