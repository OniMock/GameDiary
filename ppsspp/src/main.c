/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Production Tracker Main Entry Point
 * -------------------------------------------------------------
 */

#ifndef TESTING
#include <pspkernel.h>
#include <pspthreadman.h>
#include <pspiofilemgr.h>
#include <pspkerror.h>
#else
#include "mock_pspkernel.h"
#ifndef PSP_MODULE_INFO
#define PSP_MODULE_INFO(name, attr, major, minor)
#endif
#ifndef PSP_NO_CREATE_MAIN_THREAD
#define PSP_NO_CREATE_MAIN_THREAD()
#endif
#ifndef PSP_HEAP_SIZE_KB
#define PSP_HEAP_SIZE_KB(size_kb)
#endif
#endif
#include <stdio.h>
#include <string.h>

#include "common/db_schema.h"
#include "game_detector.h"
#include "ppsspp_emu_api.h"
#include "tracker_core.h"
#include "plugin_config.h"
#include "recovery_manager.h"
#include "journal_consolidator.h"

// PSP Module Info: Name, Attributes (0 = User Mode), Major Version, Minor Version
PSP_MODULE_INFO("GameDiaryPPSSPP", 0, 1, 0);
PSP_HEAP_SIZE_KB(1024);
PSP_NO_CREATE_MAIN_THREAD();

static SceUID g_thid = -1;
static SceUID g_evid = -1;
static volatile int g_running = 1;
static volatile int g_shutdown_status = GDIARY_OK;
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

static int tracker_wait_tick_or_stop(SceUInt micro_seconds) {
    if (!g_running) {
        return 1;
    }

    if (g_evid >= 0) {
        SceUInt timeout = micro_seconds;
        u32 out_bits = 0;
        int res = sceKernelWaitEventFlagCB(g_evid, 1, PSP_EVENT_WAITOR | PSP_EVENT_WAITCLEAR, &out_bits, &timeout);
        if (res == 0 || (out_bits & 1)) {
            return 1; // Stop signaled
        }
        if (res == (int)SCE_KERNEL_ERROR_WAIT_TIMEOUT) {
            // Normal interval elapsed without stop signal
            return !g_running;
        }
        // Abnormal Event Flag error (e.g. EVF deleted, CAN_NOT_WAIT, invalid handle)
        // Apply fallback delay to avoid tight spinning and check g_running
        sceKernelDelayThread((micro_seconds > 100000) ? 100000 : micro_seconds);
        return !g_running;
    } else {
        // Fallback: poll in 100ms slices if event flag unavailable
        SceUInt elapsed = 0;
        while (g_running && elapsed < micro_seconds) {
            SceUInt slice = (micro_seconds - elapsed > 100000) ? 100000 : (micro_seconds - elapsed);
            sceKernelDelayThread(slice);
            elapsed += slice;
        }
        return !g_running;
    }
}

static int tracker_thread_entry(SceSize args, void *argp) {
    (void)args;
    (void)argp;

    tracker_log("[GameDiaryPPSSPP] Thread entered.\n");

    // Load plugin configuration (reads ms0:/PSP/COMMON/GameDiary/plugin.dat)
    plugin_config_init();
    const PluginConfigRuntime *cfg = plugin_config_get();
    char cfg_msg[192];
    snprintf(cfg_msg, sizeof(cfg_msg),
             "[GameDiaryPPSSPP] Loaded plugin.dat: icon_enabled=%d psp=%d ps1=%d hb=%d app=%d unk=%d hotkey=%d\n",
             cfg->icon_enabled, cfg->capture_psp, cfg->capture_ps1, cfg->capture_homebrew,
             cfg->capture_psp_app, cfg->capture_unknown, cfg->hotkey_enabled);
    tracker_log(cfg_msg);

    // Poll for game detection (up to 3 seconds) BEFORE boot recovery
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

    // Check self-exclusion: Don't track GameDiary itself and NEVER run boot recovery inside GameDiary
    int is_self = 0;
    char active_mod[32];
    memset(active_mod, 0, sizeof(active_mod));
    if (game_detector_get_active_module(active_mod, sizeof(active_mod), NULL, NULL) == GDIARY_OK) {
        if (strcmp(active_mod, "GameDiaryApp") == 0 || strcmp(active_mod, "GameDiary") == 0) {
            is_self = 1;
        }
    }
    if (!is_self && detected) {
        if (strcmp(info.game_id, GDIARY_SELF_ID) == 0 ||
            (info.is_homebrew && strstr(info.found_pbp_path, "GAMEDIARY") != NULL)) {
            is_self = 1;
        }
    }

    if (is_self) {
        tracker_log("[GameDiaryPPSSPP] Self-exclusion triggered. Skipping tracker and boot recovery.\n");
        ppsspp_send_debug_output("[GameDiaryPPSSPP] Self-detected GameDiary, skipping tracker and recovery.\n", 69);
        while (g_running) {
            if (tracker_wait_tick_or_stop(1000000)) {
                break;
            }
        }
        return 0;
    }

    if (!detected) {
        tracker_log("[GameDiaryPPSSPP] No game or homebrew detected. Tracker idle.\n");
        ppsspp_send_debug_output("[GameDiaryPPSSPP] No game or homebrew detected. Tracker idle.\n", 61);
        while (g_running) {
            if (tracker_wait_tick_or_stop(1000000)) {
                break;
            }
        }
        return 0;
    }

    // Boot recovery runs ONLY for actual games/homebrews being tracked, never for GameDiary itself
    tracker_log("[GameDiaryPPSSPP] Running boot recovery...\n");
    RecoveryResult boot_rec;
    int rec_ret = recovery_manager_check_and_recover("ms0:/PSP/COMMON/GameDiary/db", "ms0:/PSP/COMMON/GameDiary/db/journals", &boot_rec);
    char boot_msg[256];
    snprintf(boot_msg, sizeof(boot_msg), "[GameDiaryPPSSPP] Boot recovery finished: ret=%d status=%d gen=%u games=%u sessions=%u details='%s'\n",
             rec_ret, boot_rec.status, (unsigned int)boot_rec.generation_id, (unsigned int)boot_rec.games_count, (unsigned int)boot_rec.sessions_count, boot_rec.details);
    tracker_log(boot_msg);

    // Category filter: check if tracking this category is enabled in plugin.dat
    if (!plugin_config_should_capture(&info)) {
        char cmsg[192];
        snprintf(cmsg, sizeof(cmsg),
                 "[GameDiaryPPSSPP] Tracking disabled by plugin.dat for game %s (cat='%s', hb=%d). Tracker idle.\n",
                 info.game_id, info.category, info.is_homebrew);
        tracker_log(cmsg);
        ppsspp_send_debug_output(cmsg, strlen(cmsg));
        while (g_running) {
            if (tracker_wait_tick_or_stop(1000000)) {
                break;
            }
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
        if (tracker_wait_tick_or_stop(1000000)) {
            break; // Stop signaled immediately, exit loop without extra tick
        }
        if (!g_running) {
            break;
        }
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
    int shut_res = tracker_core_shutdown(&g_tracker);
    if (shut_res != GDIARY_OK) {
        char smsg[128];
        snprintf(smsg, sizeof(smsg), "[GameDiaryPPSSPP] Warning: tracker_core_shutdown returned error: %d\n", shut_res);
        tracker_log(smsg);
    }
    g_shutdown_status = shut_res;
    tracker_log("[GameDiaryPPSSPP] Shutdown complete.\n");
    return 0; // Worker thread entry point MUST always return 0 on normal exit
}

int module_start(SceSize args, void *argp) {
    (void)args;
    (void)argp;

    ppsspp_send_debug_output("[GameDiaryPPSSPP] module_start() called\n", 40);

    g_running = 1;

    // Create Event Flag for immediate wake-up BEFORE creating worker thread
    g_evid = sceKernelCreateEventFlag("GameDiaryStopEvf", 0, 0, NULL);
    if (g_evid < 0) {
        tracker_log("[GameDiaryPPSSPP] Error: Failed to create stop event flag\n");
        ppsspp_send_debug_output("[GameDiaryPPSSPP] Failed to create stop event flag\n", 51);
        return g_evid;
    }

    // Create background worker thread with user priority (0x18) and 64KB stack
    g_thid = sceKernelCreateThread("GameDiaryTrackThread", tracker_thread_entry, 0x18, 0x10000, 0, NULL);
    if (g_thid >= 0) {
        int start_res = sceKernelStartThread(g_thid, 0, NULL);
        if (start_res < 0) {
            tracker_log("[GameDiaryPPSSPP] Failed to start thread\n");
            sceKernelDeleteThread(g_thid);
            g_thid = -1;
            if (g_evid >= 0) {
                int evf_res = sceKernelDeleteEventFlag(g_evid);
                if (evf_res >= 0 || evf_res == (int)SCE_KERNEL_ERROR_UNKNOWN_EVFID) {
                    g_evid = -1;
                }
            }
            return start_res;
        }
    } else {
        ppsspp_send_debug_output("[GameDiaryPPSSPP] Failed to create thread\n", 42);
        if (g_evid >= 0) {
            int evf_res = sceKernelDeleteEventFlag(g_evid);
            if (evf_res >= 0 || evf_res == (int)SCE_KERNEL_ERROR_UNKNOWN_EVFID) {
                g_evid = -1;
            }
        }
        return g_thid;
    }

    return 0;
}

int module_stop(SceSize args, void *argp) {
    (void)args;
    (void)argp;

    ppsspp_send_debug_output("[GameDiaryPPSSPP] module_stop() called\n", 39);

    // 1. Signal that shutdown is requested
    g_running = 0;

    // Idempotent guard: if thread is not active, clean up any event flag and return 0
    if (g_thid < 0) {
        if (g_evid >= 0) {
            int evf_res = sceKernelDeleteEventFlag(g_evid);
            if (evf_res >= 0 || evf_res == (int)SCE_KERNEL_ERROR_UNKNOWN_EVFID) {
                g_evid = -1;
            } else {
                char err_msg[128];
                snprintf(err_msg, sizeof(err_msg), "[GameDiaryPPSSPP] Warning: sceKernelDeleteEventFlag failed: 0x%08X\n", (unsigned int)evf_res);
                tracker_log(err_msg);
                return evf_res;
            }
        }
        return 0;
    }

    // 2. Wake up worker immediately via Event Flag
    if (g_evid >= 0) {
        int set_res = sceKernelSetEventFlag(g_evid, 1);
        if (set_res < 0) {
            char err_msg[128];
            snprintf(err_msg, sizeof(err_msg), "[GameDiaryPPSSPP] Warning: Failed to set stop event flag: 0x%08X\n", (unsigned int)set_res);
            tracker_log(err_msg);
            // Non-fatal: worker fallback 1.0s timeout in tracker_wait_tick_or_stop will still wake it up
        }
    }

    // 3. Wait cooperatively for the worker thread to exit completely.
    // Rule: Never use terminate/delete; never return while thread is still running.
    int thread_confirmed_dead = 0;

    while (!thread_confirmed_dead) {
        SceUInt wait_chunk = 250000; // 250ms chunks
        int wait_res = sceKernelWaitThreadEnd(g_thid, &wait_chunk);
        (void)wait_res;

        // Inspect real thread status via sceKernelReferThreadStatus
        SceKernelThreadInfo info;
        memset(&info, 0, sizeof(info));
        info.size = sizeof(info);
        int ref_res = sceKernelReferThreadStatus(g_thid, &info);

        if (ref_res >= 0) {
            // Real thread info successfully retrieved: verify actual status
            if (info.status & PSP_THREAD_KILLED) {
                // Thread manager killed the thread (e.g. stack overflow/crash).
                // This is an unexpected lifecycle failure: cooperative shutdown was NOT cleanly executed!
                //
                // CRITICAL ASYNC I/O LIFETIME RULE (PPSSPP v1.20.4, commit fa50bb1):
                // In PPSSPP v1.20.4, sceIoWrite() passes a raw pointer to the worker's stack to
                // AsyncIOManager (ev.buf = data_ptr) which executes on native thread ioManagerThread.
                // If the worker thread was killed during or immediately following an async write,
                // calling sceKernelDeleteThread(g_thid) invokes PSPThread::Cleanup() -> FreeStack(),
                // immediately freeing the 64KB stack block in userMemory. If ioManagerThread is still
                // executing or about to execute WriteFile(), this causes a severe Use-After-Free / race condition.
                //
                // Therefore, we MUST NOT delete the thread kernel object when PSP_THREAD_KILLED is detected.
                // Retaining g_thid keeps the stack memory pinned and valid during individual module unload
                // (sceKernelUnloadModule), where module code memory is freed but thread objects remain intact.
                //
                // HOST ARCHITECTURE LIMITATION & THREE-SCENARIO TEARDOWN ORDER (PPSSPP v1.20.4, commit fa50bb1):
                // 1. Scenario A (Individual Module Unload / sceKernelUnloadModule):
                //    module->Cleanup() calls FreeCodeMemory() (.text/.data/.bss).
                //    Because g_thid was NOT deleted, the thread object remains in kernelObjects and its 64KB
                //    stack remains intact in userMemory. When ioManagerThread executes, it accesses valid stack memory.
                // 2. Scenario B (Executable Reload / sceKernelLoadExec) & Scenario C (Global Shutdown / CPU_Shutdown):
                //    PPSSPP executes __KernelShutdown() (Core/HLE/sceKernel.cpp:181-226).
                //    At line 190, kernelObjects.Clear() unconditionally deletes ALL thread objects, calling
                //    PSPThread::Cleanup() -> FreeStack(), releasing all stacks in userMemory.
                //    At line 219, __IoShutdown() calls ioManager.SyncThread() and joins ioManagerThread.
                //    Because line 190 precedes line 219, retaining g_thid CANNOT prevent FreeStack() during global
                //    shutdown or LoadExec. If an asynchronous I/O operation was in flight on the worker stack
                //    when the thread died, a host race condition exists if global shutdown or LoadExec is triggered
                //    before the native I/O thread finishes writing. Guest code cannot intercept or reorder host shutdown.
                // 3. sceIoLseek only invokes ioManager.SyncThread() if ioManager.HasOperation(f->handle)
                //    is true for that specific file handle. If the worker was killed during consolidation,
                //    session flush, or recovery, the pending I/O may reside on another descriptor
                //    (e.g. sessions.tmp, games.tmp, manifest.dat) while g_tracker.engine.fd is closed (-1)
                //    or idle. Guest code has no supported mechanism to enumerate or drain anonymous fds.
                // 4. sceIoClose() returns SCE_KERNEL_ERROR_ASYNC_BUSY (0x80020329) if an operation is
                //    pending on the handle, rather than waiting for completion.
                // 5. sceIoSync() is a complete no-op in PPSSPP v1.20.4.
                //
                // Therefore, attempting to seek/close g_tracker.engine.fd is a best-effort cleanup of the
                // primary engine descriptor only, NOT a guarantee of global AsyncIO draining.
                if (g_tracker.engine.fd >= 0) {
                    sceIoLseek(g_tracker.engine.fd, 0, PSP_SEEK_CUR);
                    int close_res = sceIoClose(g_tracker.engine.fd);
                    if (close_res < 0) {
                        char cmsg[128];
                        snprintf(cmsg, sizeof(cmsg), "[GameDiaryPPSSPP] Note: sceIoClose returned 0x%08X (busy/pending)\n", (unsigned int)close_res);
                        tracker_log(cmsg);
                    }
                    g_tracker.engine.fd = -1;
                    g_tracker.engine.is_open = 0;
                }
                char err_msg[256];
                snprintf(err_msg, sizeof(err_msg),
                         "[GameDiaryPPSSPP] Error: Worker thread was KILLED unexpectedly (status=0x%02X). "
                         "Preserving stack memory to prevent AsyncIO Use-After-Free. Returning CAN_NOT_STOP.\n",
                         (unsigned int)info.status);
                tracker_log(err_msg);
                ppsspp_send_debug_output(err_msg, strlen(err_msg));

                // Retain g_thid intentionally: do NOT call sceKernelDeleteThread(g_thid)
                // Delete Event Flag as it holds no I/O buffer
                if (g_evid >= 0) {
                    sceKernelDeleteEventFlag(g_evid);
                    g_evid = -1;
                }
                return (int)SCE_KERNEL_ERROR_CAN_NOT_STOP;
            }
            if (info.status & PSP_THREAD_STOPPED) {
                thread_confirmed_dead = 1;
                break;
            }
            // Thread is still RUNNING, READY, WAITING or SUSPENDED.
            // module_stop MUST NOT return while thread is running!
            // Delay briefly and continue waiting.
            sceKernelDelayThread(10000); // 10ms
        } else {
            // sceKernelReferThreadStatus failed.
            // Rule 8: Do NOT assume SCE_KERNEL_ERROR_UNKNOWN_THID means thread finished.
            // Check exit status as a secondary check if thread is dormant.
            int exit_status = sceKernelGetThreadExitStatus(g_thid);
            if (exit_status != (int)SCE_KERNEL_ERROR_NOT_DORMANT &&
                exit_status != (int)SCE_KERNEL_ERROR_UNKNOWN_THID &&
                exit_status >= 0) {
                thread_confirmed_dead = 1;
                break;
            }
            // Delay briefly before retrying
            sceKernelDelayThread(10000); // 10ms
        }
    }

    // 4. Thread confirmed DORMANT: safely delete thread kernel object to release stack
    int del_res = sceKernelDeleteThread(g_thid);
    if (del_res < 0) {
        char err_msg[128];
        snprintf(err_msg, sizeof(err_msg), "[GameDiaryPPSSPP] Error: sceKernelDeleteThread failed: 0x%08X\n", (unsigned int)del_res);
        tracker_log(err_msg);
        return del_res;
    }
    g_thid = -1;

    // 5. Delete Event Flag after thread has terminated and been deleted
    if (g_evid >= 0) {
        int evf_res = sceKernelDeleteEventFlag(g_evid);
        if (evf_res < 0 && evf_res != (int)SCE_KERNEL_ERROR_UNKNOWN_EVFID) {
            char err_msg[128];
            snprintf(err_msg, sizeof(err_msg), "[GameDiaryPPSSPP] Warning: sceKernelDeleteEventFlag failed: 0x%08X\n", (unsigned int)evf_res);
            tracker_log(err_msg);
            return evf_res;
        }
        g_evid = -1;
    }

    tracker_log("[GameDiaryPPSSPP] module_stop() completed safely.\n");
    return 0;
}

#ifndef TESTING
// Minimal exit handler required by newlib libc when building PRX with -nostartfiles
void _exit(int status) {
    (void)status;
    while (1) {
        sceKernelDelayThread(1000000);
    }
}
#else
/* Testing helper exports */
void main_test_set_thid(SceUID thid) { g_thid = thid; }
SceUID main_test_get_thid(void) { return g_thid; }
void main_test_set_evid(SceUID evid) { g_evid = evid; }
SceUID main_test_get_evid(void) { return g_evid; }
void main_test_set_running(int r) { g_running = r; }
int main_test_get_running(void) { return g_running; }
TrackerCore *main_test_get_tracker(void) { return &g_tracker; }
int main_test_wait_tick_or_stop(SceUInt usec) { return tracker_wait_tick_or_stop(usec); }
int main_test_tracker_thread_entry(SceSize args, void *argp) { return tracker_thread_entry(args, argp); }
int main_test_get_shutdown_status(void) { return g_shutdown_status; }
void main_test_set_shutdown_status(int s) { g_shutdown_status = s; }
#endif
