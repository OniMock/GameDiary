/**
 * -------------------------------------------------------------
 *  GameDiary
 *  Playtime Tracking System for the PlayStation Portable (PSP)
 *
 *  Developed by OniMock
 *  © 2026 OniMock. All rights reserved.
 * -------------------------------------------------------------
 */

#include "app/ui/screen.h"
#include "app/ui/ui_components.h"
#include "app/ui/ui_layout.h"
#include "app/ui/ui_popup.h"
#include "app/ui/ui_loading.h"
#include "app/i18n/i18n.h"
#include "app/render/renderer.h"
#include "app/render/qr_render.h"
#include "app/audio/audio_manager.h"
#include "app/data/data_backup.h"
#include "app/data/data_loader.h"
#include "app/network/network_manager.h"
#include "app/network/http_client.h"
#include "common/utils.h"
#include "common/db_schema.h"
#include "common/debug.h"
#include <pspkernel.h>
#include <pspctrl.h>
#include <psputility.h>
#include <psputility_modules.h>
#include <pspnet_apctl.h>
#include <pspwlan.h>
#include <pspgu.h>
#include <pspdisplay.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app/ui/ui_style.h"

#define BACKUP_MENU_COUNT 3

static void backup_draw(void); // Forward declaration

static int g_selection = 0;
static bool s_confirm_import = false;

static u32 s_loading_start_ms = 0;
static bool s_is_changing = false;
static int s_pending_action = -1; // 1: Export, 2: Import

static bool s_showing_qr = false;
static char s_web_id[16] = {0};
static char s_web_url[128] = {0};

static volatile int s_backup_upload_done = 0;
static int s_backup_upload_ret = 0;
static char* s_upload_json_data = NULL;

static const char* s_result_lines[2];
static PopupData s_result_popup;

static void show_result(MessageId title_id, u32 title_color, MessageId msg_id, const char* line2) {
    s_result_lines[0] = i18n_get(msg_id);
    s_result_lines[1] = line2 ? line2 : "";
    s_result_popup.title = i18n_get(title_id);
    s_result_popup.title_color = title_color;
    s_result_popup.icon = &GD_IMG_ICON_BACKUP_32_PNG;
    s_result_popup.lines = s_result_lines;
    s_result_popup.line_count = (line2 && line2[0] != '\0') ? 2 : 1;
    s_result_popup.show_close_hint = true;
    popup_open(&s_result_popup);
}

static const char* s_helper_lines[8];
static PopupData s_helper_data;

static void backup_init(void) {
    g_selection = 0;
    s_confirm_import = false;
    s_is_changing = false;
    s_pending_action = -1;
    s_showing_qr = false;
    s_web_id[0] = '\0';
    s_web_url[0] = '\0';
    qr_render_clear_cache();

    s_helper_lines[0] = i18n_get(MSG_HELP_CONTROLS);
    s_helper_lines[1] = i18n_get(MSG_HELP_BTN_X_SELECT);
    s_helper_lines[2] = i18n_get(MSG_HELP_BTN_O_BACK);
    s_helper_lines[3] = i18n_get(MSG_HELP_BTN_ARROWS_NAVIGATE);
    s_helper_lines[4] = i18n_get(MSG_HELP_BTN_START_MENU);
    s_helper_lines[5] = "";
    s_helper_lines[6] = i18n_get(MSG_HELP_INFO_LABEL);
    s_helper_lines[7] = i18n_get(MSG_HELP_DESC_BACKUP);

    s_helper_data.title = i18n_get(MSG_HELP_TITLE);
    s_helper_data.icon = &GD_IMG_ICON_HELPER_32_PNG;
    s_helper_data.lines = s_helper_lines;
    s_helper_data.line_count = 8;
    s_helper_data.show_close_hint = true;
}

static int s_operation_result = 0;
static int s_active_action = 0; // 1: Export, 2: Import
static char s_path_buffer[128];

static int backup_upload_worker_thread(SceSize args, void *argp) {
    (void)args; (void)argp;
    s_backup_upload_ret = http_client_upload_backup(s_upload_json_data, s_web_id, sizeof(s_web_id), s_web_url, sizeof(s_web_url));
    s_backup_upload_done = 1;
    return 0;
}

static void backup_export_web_flow(void) {
    ui_loading_show(i18n_get(MSG_BACKUP_WEB_UPLOADING));

    // Finish current frame that main.c started so we can run Utility securely outside GU List
    renderer_end_frame();

    debug_log("NET", "WLAN switch: %d", sceWlanGetSwitchState());
    debug_log("NET", "WLAN power: %d", sceWlanDevIsPowerOn());
    int apstate = 0;
    sceNetApctlGetState(&apstate);
    debug_log("NET", "APCtl state: %d", apstate);

    if (network_manager_init() < 0) {
        ui_loading_hide();
        renderer_start_frame();
        show_result(MSG_ERROR, COLOR_DANGER, MSG_BACKUP_WEB_CONN_ERROR, NULL);
        network_manager_shutdown();
        return;
    }
    ui_loading_hide();

    static __attribute__((aligned(16))) pspUtilityNetconfData data;
    memset(&data, 0, sizeof(data));
    data.base.size = sizeof(pspUtilityNetconfData);

    int lang = 0;
    sceUtilityGetSystemParamInt(PSP_SYSTEMPARAM_ID_INT_LANGUAGE, &lang);
    data.base.language = lang;

    int buttons = 0;
    sceUtilityGetSystemParamInt(PSP_SYSTEMPARAM_ID_INT_UNKNOWN, &buttons);
    data.base.buttonSwap = buttons;

    struct pspUtilityNetconfAdhoc adhocparam;
    memset(&adhocparam, 0, sizeof(adhocparam));

    data.base.graphicsThread = 0x11;
    data.base.accessThread   = 0x13;
    data.base.fontThread     = 0x12;
    data.base.soundThread    = 0x10;
    data.action              = 3; // PSP_NETCONF_ACTION_CONNECTAP
    data.hotspot             = 0;
    data.adhocparam          = &adhocparam;

    ui_loading_show(i18n_get(MSG_BACKUP_WEB_UPLOADING));

    int init_res = sceUtilityNetconfInitStart(&data);
    debug_log("NET", "sceUtilityNetconfInitStart returned 0x%08X", init_res);

    int done = 0;
    while (!done) {
        renderer_start_frame();
        backup_draw();
        sceGuFinish();
        sceGuSync(0, 0);

        switch (sceUtilityNetconfGetStatus()) {
            case PSP_UTILITY_DIALOG_NONE:
                done = 1;
                break;

            case PSP_UTILITY_DIALOG_VISIBLE:
                sceUtilityNetconfUpdate(1);
                break;

            case PSP_UTILITY_DIALOG_QUIT:
                sceUtilityNetconfShutdownStart();
                done = 1;
                break;

            case PSP_UTILITY_DIALOG_FINISHED:
                done = 1;
                break;

            default:
                break;
        }

        sceDisplayWaitVblankStart();
        renderer_swap_buffers();
    }

#ifdef GDIARY_PPSSPP_BUILD
    int state = 0;
    sceNetApctlGetState(&state);
    debug_log("NET", "Post-netconf APCTL state: %d", state);
    if (state != 4) {
        int con_ret = sceNetApctlConnect(1);
        debug_log("NET", "sceNetApctlConnect(1) returned: 0x%08X", con_ret);
        for (int wait_i = 0; wait_i < 60 && state != 4; wait_i++) {
            sceKernelDelayThread(16000);
            sceNetApctlGetState(&state);
        }
        debug_log("NET", "APCTL state after wait loop: %d", state);
    }
#else
    int state = 0; // PSP_NET_APCTL_STATE_DISCONNECTED
    sceNetApctlGetState(&state);
#endif

    if (state != 4) { // PSP_NET_APCTL_STATE_GOT_IP
        debug_log("NET", "No IP after netconf wait, final state: %d", state);
        ui_loading_hide();
        network_manager_shutdown();
        return;
    }

    // Serialize backup data to JSON string
    char* json_str = data_backup_create_json_string();
    if (!json_str) {
        debug_log("BACKUP", "Failed to create backup JSON string.");
        ui_loading_hide();
        show_result(MSG_ERROR, COLOR_DANGER, MSG_BACKUP_ERROR, NULL);
        network_manager_shutdown();
        return;
    }
    s_upload_json_data = json_str;

    ui_loading_show(i18n_get(MSG_BACKUP_WEB_UPLOADING));

    s_backup_upload_done = 0;
    s_backup_upload_ret = -1;

#ifdef GDIARY_PPSSPP_BUILD
    SceUID thid = sceKernelCreateThread("http_backup_worker", backup_upload_worker_thread, 0x18, 0x10000, 0, 0);
#else
    SceUID thid = sceKernelCreateThread("http_backup_worker", backup_upload_worker_thread, 0x20, 0x10000, 0, 0);
#endif
    if (thid >= 0) {
        debug_log("HTTP", "Backup upload worker thread created (ID: 0x%08X)", thid);
        sceKernelStartThread(thid, 0, 0);
    } else {
        debug_log("HTTP", "Thread creation failed (0x%08X). Running fallback...", thid);
        s_backup_upload_ret = http_client_upload_backup(s_upload_json_data, s_web_id, sizeof(s_web_id), s_web_url, sizeof(s_web_url));
        s_backup_upload_done = 1;
    }

    while (!s_backup_upload_done) {
        renderer_start_frame();
        backup_draw();
        ui_loading_update();
        ui_loading_render();
        sceGuFinish();
        sceGuSync(0, 0);
        sceDisplayWaitVblankStart();
        renderer_swap_buffers();

        /* Yield execution to other threads (like the http_backup_worker)
         * to prevent the main loop from starving the network task. */
#ifdef GDIARY_PPSSPP_BUILD
        sceKernelDelayThread(1000);
#else
        sceKernelDelayThread(0);
#endif
    }

    /* Release the kernel thread object now that it has finished. */
    if (thid >= 0) {
        debug_log("HTTP", "Cleaning up thread ID: 0x%08X", thid);
        sceKernelDeleteThread(thid);
    } else {
        debug_log("HTTP", "No thread cleanup needed (fallback was used)");
    }

    ui_loading_hide();

    free(json_str);
    s_upload_json_data = NULL;

    if (s_backup_upload_ret == 0) {
        qr_render_cache(s_web_url);
        s_showing_qr = true;
    } else {
        show_result(MSG_ERROR, COLOR_DANGER, MSG_BACKUP_WEB_CONN_ERROR, NULL);
    }

    network_manager_shutdown();
}

static void backup_update(u32 buttons, u32 pressed) {
    (void)buttons;

    if (s_showing_qr) {
        if (pressed & PSP_CTRL_CIRCLE) {
            audio_play_sfx(SFX_CANCEL);
            s_showing_qr = false;
            qr_render_clear_cache();
        }
        return;
    }

    if (pressed & PSP_CTRL_LTRIGGER) {
        popup_open(&s_helper_data);
        return;
    }

    if (s_is_changing) {
        u32 elapsed = utils_get_time_ms() - s_loading_start_ms;

        // Step 1: Perform the work on the first frame after show
        if (s_pending_action != -1 && elapsed > 16) {
            s_active_action = s_pending_action;
            s_pending_action = -1; // Work done marker

            if (s_active_action == 1) { // Export
                s_operation_result = data_backup_export();
            } else if (s_active_action == 2) { // Import
                s_operation_result = data_backup_import();
                if (s_operation_result == 0) {
                    data_free();
                    data_load_all();
                }
            }
        }

        // Step 2: Wait for minimum duration (1000ms) and show result
        if (s_pending_action == -1 && elapsed >= 1000) {
            ui_loading_hide();
            s_is_changing = false;
            s_confirm_import = false;

            if (s_active_action == 1) { // Export
                if (s_operation_result == 0) show_result(MSG_SUCCESS, COLOR_SUCCESS, MSG_BACKUP_EXPORT_OK, NULL);
                else show_result(MSG_ERROR, COLOR_DANGER, MSG_BACKUP_ERROR, NULL);
            } else if (s_active_action == 2) { // Import
                if (s_operation_result == 0) show_result(MSG_SUCCESS, COLOR_SUCCESS, MSG_BACKUP_IMPORT_OK, NULL);
                else if (s_operation_result == -1) {
                    snprintf(s_path_buffer, sizeof(s_path_buffer), "%s%s%s", 
                        utils_get_device_prefix(), GDIARY_BASE_DIR, BACKUP_JSON_FILENAME);
                    show_result(MSG_ERROR, COLOR_DANGER, MSG_BACKUP_NOT_FOUND, s_path_buffer);
                }
                else show_result(MSG_ERROR, COLOR_DANGER, MSG_BACKUP_ERROR, NULL);
            }
        }
        return;
    }

    if (s_confirm_import) {
        if (pressed & PSP_CTRL_CROSS) {
            audio_play_sfx(SFX_CONFIRM);
            ui_loading_show(i18n_get(MSG_LOADING));
            s_loading_start_ms = utils_get_time_ms();
            s_is_changing = true;
            s_pending_action = 2; // Import
        } else if (pressed & PSP_CTRL_CIRCLE) {
            audio_play_sfx(SFX_CANCEL);
            s_confirm_import = false;
        }
        return;
    }

    if (pressed & PSP_CTRL_UP) {
        g_selection = (g_selection - 1 + BACKUP_MENU_COUNT) % BACKUP_MENU_COUNT;
        audio_play_sfx(SFX_NAVIGATE);
    }

    if (pressed & PSP_CTRL_DOWN) {
        g_selection = (g_selection + 1) % BACKUP_MENU_COUNT;
        audio_play_sfx(SFX_NAVIGATE);
    }

    if (pressed & PSP_CTRL_CROSS) {
        audio_play_sfx(SFX_CONFIRM);
        if (g_selection == 0) {
            // Export
            ui_loading_show(i18n_get(MSG_LOADING));
            s_loading_start_ms = utils_get_time_ms();
            s_is_changing = true;
            s_pending_action = 1; // Export
        } else if (g_selection == 1) {
            // Import
            s_confirm_import = true;
        } else if (g_selection == 2) {
            // Export Web
            backup_export_web_flow();
        }
    }

    if (pressed & PSP_CTRL_CIRCLE) {
        audio_play_sfx(SFX_CANCEL);
        screen_manager_pop();
    }
}

static void backup_draw(void) {
    renderer_clear(COLOR_BG);

    Rect screen_rect = {0, 0, 480, 272};
    Rect safe_rect = rect_padding(screen_rect, 20);

    ui_draw_title_auto(i18n_get(MSG_SETTINGS_BACKUP), safe_rect, &GD_IMG_ICON_BACKUP_32_PNG);

    if (s_showing_qr) {
        renderer_clear(COLOR_BG);
        ui_draw_title_auto(i18n_get(MSG_BACKUP_WEB_QR_TITLE), safe_rect, &GD_IMG_ICON_BACKUP_32_PNG);

        // QR code on the left (module scale 3 with dynamic auto-scaling, centered vertically)
        bool qr_ok = qr_render_draw(s_web_url, 35, 85, 3);
        if (!qr_ok) {
            Rect qr_err_rect = {35, 85, 130, 120};
            ui_draw_card(qr_err_rect, COLOR_CARD, COLOR_DANGER);
            Rect err_title_rect = {qr_err_rect.x + 5, qr_err_rect.y + 15, qr_err_rect.w - 10, 24};
            ui_draw_text(i18n_get(MSG_WARNING), err_title_rect, COLOR_DANGER, UI_FONT_SIZE_PRIMARY, ALIGN_CENTER);
            Rect err_text_rect = {qr_err_rect.x + 5, qr_err_rect.y + 45, qr_err_rect.w - 10, 60};
            ui_draw_text(i18n_get(MSG_BACKUP_WEB_QR_ERROR), err_text_rect, COLOR_SUBTEXT, UI_FONT_SIZE_TINY, ALIGN_CENTER);
        }

        // Info card on the right
        Rect info_rect = {180, 68, 275, 145};
        ui_draw_card(info_rect, COLOR_CARD, COLOR_BORDER);

        Rect hint_rect = {info_rect.x + 10, info_rect.y + 12, info_rect.w - 20, 20};
        ui_draw_text(i18n_get(MSG_BACKUP_WEB_QR_HINT), hint_rect, COLOR_TEXT, UI_FONT_SIZE_PRIMARY, ALIGN_CENTER);

        int sep_y = info_rect.y + 38;
        renderer_draw_rect(info_rect.x + 15, sep_y, info_rect.w - 30, 1, COLOR_BORDER);

        char code_str[64];
        snprintf(code_str, sizeof(code_str), i18n_get(MSG_BACKUP_WEB_CODE), s_web_id);
        Rect code_rect = {info_rect.x + 10, sep_y + 10, info_rect.w - 20, 24};
        ui_draw_text(code_str, code_rect, COLOR_ACCENT, UI_FONT_SIZE_TITLE_HUGE, ALIGN_CENTER);

        Rect exp_rect = {info_rect.x + 10, sep_y + 40, info_rect.w - 20, 18};
        ui_draw_text(i18n_get(MSG_BACKUP_WEB_EXPIRES), exp_rect, COLOR_SUBTEXT, UI_FONT_SIZE_SMALL, ALIGN_CENTER);

        Rect url_rect = {info_rect.x + 10, sep_y + 64, info_rect.w - 20, 16};
        ui_draw_text(s_web_url, url_rect, COLOR_SUBTEXT2, UI_FONT_SIZE_TINY, ALIGN_CENTER);

        ui_draw_hint_footer(i18n_get(MSG_HELP_BTN_O_BACK), 20, COLOR_SUBTEXT);
        return;
    }

    if (s_confirm_import) {
        Rect card_rect = {20, 80, 440, 140};
        ui_draw_card(card_rect, COLOR_CARD, COLOR_BORDER);
        
        // 1. Draw "WARNING" title in red
        Rect title_rect = {card_rect.x, card_rect.y + 10, card_rect.w, 30};
        ui_draw_text(i18n_get(MSG_WARNING), title_rect, COLOR_DANGER, UI_FONT_SIZE_TITLE_HUGE, ALIGN_CENTER);
        
        // 2. Draw a thin separator line
        int sep_y = card_rect.y + 40;
        renderer_draw_rect(card_rect.x + 20, sep_y, card_rect.w - 40, 1, COLOR_BORDER);
        
        // 3. Draw the message body
        const char *warn_text = i18n_get(MSG_BACKUP_IMPORT_WARN);
        char line1[128] = {0};
        char line2[128] = {0};
        
        const char *nl = strchr(warn_text, '\n');
        if (nl) {
            int len = nl - warn_text;
            if (len >= (int)sizeof(line1)) len = (int)sizeof(line1) - 1;
            strncpy(line1, warn_text, len);
            snprintf(line2, sizeof(line2), "%s", nl + 1);
        } else {
            snprintf(line1, sizeof(line1), "%s", warn_text);
        }

        Rect text_rect_1 = {card_rect.x, sep_y + 15, card_rect.w, 20};
        Rect text_rect_2 = {card_rect.x, sep_y + 35, card_rect.w, 20};
        
        ui_draw_text(line1, text_rect_1, COLOR_TEXT, UI_FONT_SIZE_PRIMARY, ALIGN_CENTER);
        if (line2[0] != '\0') {
            ui_draw_text(line2, text_rect_2, COLOR_TEXT, UI_FONT_SIZE_PRIMARY, ALIGN_CENTER);
        }

        if (!s_is_changing) {
            ui_draw_hint_footer(i18n_get(MSG_HELP_BTN_X_CONFIRM), 20, COLOR_SUBTEXT);
            ui_draw_hint_footer(i18n_get(MSG_HELP_BTN_O_BACK), 160, COLOR_SUBTEXT);
        }
        return;
    }

    Rect list_area = {60, 65, 360, 160};

    for (int i = 0; i < BACKUP_MENU_COUNT; i++) {
        Rect item_rect = rect_column(list_area, i, 4, 10);

        const char* label = "";
        const ImageResource* left_icon = &GD_IMG_ICON_EXPORT_32_PNG;

        if (i == 0) {
            label = i18n_get(MSG_BACKUP_EXPORT);
            left_icon = &GD_IMG_ICON_EXPORT_32_PNG;
        } else if (i == 1) {
            label = i18n_get(MSG_BACKUP_IMPORT);
            left_icon = &GD_IMG_ICON_IMPORT_32_PNG;
        } else if (i == 2) {
            label = i18n_get(MSG_BACKUP_EXPORT_WEB);
            left_icon = &GD_IMG_ICON_EXPORT_32_PNG;
        }

        ui_draw_menu_item_auto(item_rect.x, item_rect.y, item_rect.w, item_rect.h,
                         label, (i == g_selection), left_icon, NULL);
    }

    if (!s_is_changing) {
        ui_draw_standard_hints();
    }
}

Screen g_screen_backup = {
    backup_init,
    backup_update,
    backup_draw,
    NULL
};
