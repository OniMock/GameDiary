/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — In-Game On-Screen Notification Overlay
 *  Hybrid Rendering: GE Display List (VRAM) & CPU Blit (RAM)
 *  Geometry: Bottom-Left Screen Position (X=14, Y=236, 14px Margins)
 * -------------------------------------------------------------
 */

#include "osd_notification.h"
#include "ppsspp_emu_api.h"
#ifndef TESTING
#include <pspkernel.h>
#include <pspge.h>
#include <pspdisplay.h>
#include <pspiofilemgr.h>
#else
#include "mock_pspkernel.h"
#endif
#include <string.h>
#include <stdio.h>
#include <stdint.h>

#define BANNER_WIDTH_BASE   200
#define BANNER_WIDTH_MAX    248
#define BANNER_TEXT_X       20
#define BANNER_TEXT_Y       7
#define BANNER_RIGHT_PAD    8
#define BANNER_HEIGHT       22
#define BANNER_TARGET_X     14
#define BANNER_TARGET_Y     236
#define BANNER_DURATION_MS      6500U
#define BANNER_DURATION_US      6500000ULL
#define BANNER_MAX_WALLCLOCK_US 30000000ULL /* 30s hard ceiling to prevent stale banner on suspend */
#define HOOK_STALE_TIMEOUT_US   750000ULL   /* 750ms without hook callback while active => fallback */
#define FRAME_GAP_MAX_US        250000ULL   /* 250ms: pause/splash freeze threshold (hook path) */
#define FRAME_NOMINAL_US        33333ULL    /* 33.333ms (33333us): clamped single-frame cost for hook splash pauses */
#define FALLBACK_STEP_CAP_US    400000ULL   /* 400ms (400000us): max per-render credit in fallback (partial discard above 400000us up to 1500000us) */
#define FALLBACK_FREEZE_GAP_US  1500000ULL  /* 1.5s (1500000us): continuous-evidence break threshold in fallback (integral discard above 1500000us) */
#define MAX_PLAUSIBLE_STEP_MS   60000U      /* 60s max monotonic step before clamping abnormal jump */
#define WRAP_HIGH_MS            0xF0000000U
#define WRAP_LOW_MS             0x10000000U
#define MAX_FB_LINESIZE         2048
#define SCREEN_WIDTH        480
#define SCREEN_HEIGHT       272

/* Texture Dimensions (Power-of-two for PSP GE) */
#define TEX_WIDTH           256
#define TEX_HEIGHT          32

/* ABGR Color Packing Helper (0xAABBGGRR) */
#define MAKE_ABGR(r, g, b, a) \
    ((u32)(r) | ((u32)(g) << 8) | ((u32)(b) << 16) | ((u32)(a) << 24))

/* GE Command Helper */
#define GE_CMD(cmd, val) (((unsigned int)(cmd) << 24) | ((unsigned int)(val) & 0x00FFFFFF))

#define GE_CMD_NOP                 0x00
#define GE_CMD_VADDR               0x01
#define GE_CMD_IADDR               0x02
#define GE_CMD_PRIM                0x04
#define GE_CMD_END                 0x0C
#define GE_CMD_SIGNAL              0x0E
#define GE_CMD_FINISH              0x0F
#define GE_CMD_BASE                0x10
#define GE_CMD_VERTEXTYPE          0x12
#define GE_CMD_OFFSETADDR          0x13
#define GE_CMD_ORIGIN              0x14
#define GE_CMD_REGION1             0x15
#define GE_CMD_REGION2             0x16
#define GE_CMD_LIGHTINGENABLE      0x17
#define GE_CMD_DEPTHCLAMPENABLE    0x1C
#define GE_CMD_CULLFACEENABLE      0x1D
#define GE_CMD_TEXTUREMAPENABLE    0x1E
#define GE_CMD_FOGENABLE           0x1F
#define GE_CMD_DITHERENABLE        0x20
#define GE_CMD_ALPHABLENDENABLE    0x21
#define GE_CMD_ALPHATESTENABLE     0x22
#define GE_CMD_ZTESTENABLE         0x23
#define GE_CMD_STENCILTESTENABLE   0x24
#define GE_CMD_COLORTESTENABLE     0x27
#define GE_CMD_OFFSETX             0x4C
#define GE_CMD_OFFSETY             0x4D
#define GE_CMD_TEXADDR0            0xA0
#define GE_CMD_TEXBUFWIDTH0        0xA8
#define GE_CMD_TEXSIZE0            0xB8
#define GE_CMD_TEXMAPMODE          0xC0
#define GE_CMD_TEXSHADELS          0xC1
#define GE_CMD_TEXMODE             0xC2
#define GE_CMD_TEXFORMAT           0xC3
#define GE_CMD_TEXFILTER           0xC6
#define GE_CMD_TEXWRAP             0xC7
#define GE_CMD_TEXFUNC             0xC9
#define GE_CMD_TEXFLUSH            0xCB
#define GE_CMD_TEXSYNC             0xCC
#define GE_CMD_FRAMEBUFPTR         0x9C
#define GE_CMD_FRAMEBUFWIDTH       0x9D
#define GE_CMD_SCISSOR1            0xD4
#define GE_CMD_SCISSOR2            0xD5
#define GE_CMD_FRAMEBUFPIXFORMAT   0xD2
#define GE_CMD_BLENDMODE           0xDF
#define GE_CMD_ZWRITEDISABLE       0xE7
#define GE_PRIM_RECTANGLES         6

/* 2D Textured Vertex with Explicit Color (Through Mode) */
typedef struct {
    float u;
    float v;
    unsigned int color; /* ABGR: 0xFFFFFFFF */
    float x;
    float y;
    float z;
} __attribute__((aligned(4))) TexturedVertex2D;

/* 8x8 ASCII Bitmap Font (0x20..0x7E) */
static const u8 s_font[95 * 8] = {
    #include "font_data.inc"
};

/* Static buffers aligned for GE DMA */
static PspGeContext s_ge_context __attribute__((aligned(16)));
static PspGeListArgs s_ge_list_args __attribute__((aligned(16)));
static unsigned int s_dlist[128] __attribute__((aligned(16)));
static TexturedVertex2D s_vertices[2] __attribute__((aligned(16)));
static u32 s_toast_texture[TEX_WIDTH * TEX_HEIGHT] __attribute__((aligned(16)));

/* State variables (protected by s_osd_sema) */
static int s_active = 0;
static int s_is_on = 1;
static int s_banner_width = BANNER_WIDTH_BASE;
static int s_is_error_banner = 0;
static char s_active_text[32] = "GameDiary Tracker ON";
static u32 s_prev_now_ms = 0;
static int s_prev_now_ms_set = 0;
static u64 s_osd_clock_us = 0;
static u64 s_request_time_us = 0;
static int s_request_time_set = 0;
static u64 s_first_draw_time_us = 0;
static u64 s_last_frame_us = 0;
static int s_first_draw_done = 0;
static int s_prev_render_valid = 0;
static u64 s_active_rendered_us = 0;
static u32 s_rendered_frames = 0;
static u32 s_seq_id = 0;
static int s_hook_installed = 0;
static u32 s_hook_count = 0;
static u64 s_last_hook_real_us = 0;
static int s_fallback_active = 0;
static u32 s_ge_draws = 0;
static u32 s_cpu_draws = 0;
static SceUID s_osd_sema = -1;
static int s_sema_fail_logged = 0;
#ifdef TESTING
static int s_test_enforce_psp_addr = 0;
#endif

#ifndef TESTING
static u32 s_hooked_stub_addr = 0;
static u32 s_hooked_stub_table_addr = 0;
static SceUID s_hooked_modid = -1;
static u32 s_orig_instr0 = 0;
static u32 s_orig_instr1 = 0;
static u32 s_jump_instr = 0;
static int s_logged_jit_runblock = 0;

static int is_user_ram_range_valid(u32 addr, u32 size) {
    if (size == 0) return 0;
    if (addr < 0x08800000U || addr >= 0x0A000000U) return 0;
    if (size > (0x0A000000U - addr)) return 0;
    return 1;
}

static int is_stub_address_valid(u32 addr) {
    if (!is_user_ram_range_valid(addr, 8U)) {
        return 0;
    }
    if ((addr & 3U) != 0) {
        return 0;
    }
    if (addr == (u32)(uintptr_t)&sceDisplaySetFrameBuf) {
        return 0;
    }
    return 1;
}

static int validate_scedisplay_stub_table(const SceLibraryStubTable *stub) {
    u32 table_addr = (u32)(uintptr_t)stub;
    if (!is_user_ram_range_valid(table_addr, (u32)sizeof(SceLibraryStubTable)) || (table_addr & 3U) != 0) {
        return 0;
    }
    u32 name_addr = (u32)(uintptr_t)stub->libname;
    if (!is_user_ram_range_valid(name_addr, 11U)) {
        return 0;
    }
    if (strncmp(stub->libname, "sceDisplay", 11) != 0) {
        return 0;
    }
    u32 count = (u32)stub->stubcount;
    if (count == 0 || count > 256U) {
        return 0;
    }
    u32 nidtable_addr = (u32)(uintptr_t)stub->nidtable;
    u32 stubtable_addr = (u32)(uintptr_t)stub->stubtable;
    if ((nidtable_addr & 3U) != 0 || !is_user_ram_range_valid(nidtable_addr, count * 4U)) {
        return 0;
    }
    if ((stubtable_addr & 3U) != 0 || !is_user_ram_range_valid(stubtable_addr, count * 8U)) {
        return 0;
    }
    return 1;
}

static int verify_stub_entry_in_table(const SceLibraryStubTable *stub, u32 stub_addr) {
    if (!validate_scedisplay_stub_table(stub)) {
        return 0;
    }
    u32 stubtable_addr = (u32)(uintptr_t)stub->stubtable;
    u32 stub_end = stubtable_addr + ((u32)stub->stubcount * 8U);
    if (stub_addr < stubtable_addr || stub_addr >= stub_end) {
        return 0;
    }
    if (((stub_addr - stubtable_addr) & 7U) != 0) {
        return 0;
    }
    u32 f = (stub_addr - stubtable_addr) / 8U;
    const u32 *nidtable = (const u32 *)stub->nidtable;
    return (nidtable[f] == 0x289D82FEU) ? 1 : 0;
}

static int is_external_module_loaded_for_stub(u32 stub_addr, u32 stub_table_addr, SceUID expected_modid) {
    SceUID self_modid = sceKernelGetModuleIdByAddress((const void *)&osd_notification_init);
    SceUID modid = sceKernelGetModuleIdByAddress((const void *)(uintptr_t)stub_addr);
    if (modid < 0 || (self_modid >= 0 && modid == self_modid)) {
        return 0;
    }
    if (expected_modid >= 0 && modid != expected_modid) {
        return 0;
    }
    if (stub_table_addr != 0) {
        SceUID tbl_modid = sceKernelGetModuleIdByAddress((const void *)(uintptr_t)stub_table_addr);
        if (tbl_modid != modid) {
            return 0;
        }
    }
    return 1;
}

static int verify_stub_belongs_to_scedisplay(u32 stub_addr) {
    if (!is_stub_address_valid(stub_addr)) return 0;

    if (stub_addr == s_hooked_stub_addr && s_hooked_stub_table_addr != 0) {
        if (is_external_module_loaded_for_stub(stub_addr, s_hooked_stub_table_addr, s_hooked_modid) &&
            verify_stub_entry_in_table((const SceLibraryStubTable *)(uintptr_t)s_hooked_stub_table_addr, stub_addr)) {
            return 1;
        }
        return 0;
    }

    u32 *search = (u32 *)0x08800000;
    u32 *end = (u32 *)0x09800000;

    while (search < end) {
        if (*search >= 0x08800000U && *search < 0x0A000000U) {
            const SceLibraryStubTable *stub = (const SceLibraryStubTable *)search;
            if (verify_stub_entry_in_table(stub, stub_addr) &&
                is_external_module_loaded_for_stub(stub_addr, (u32)(uintptr_t)stub, -1)) {
                return 1; /* Verified: matches sceDisplaySetFrameBuf in loaded external module */
            }
        }
        search++;
    }
    return 0;
}
#endif

/* Pre-render toast notification into static RGBA texture buffer */
static void prepare_toast_texture(const char *text, int is_on) {
    memset(s_toast_texture, 0, sizeof(s_toast_texture));

    const char *default_msg = is_on ? "GameDiary Tracker ON" : "GameDiary Tracker OFF";
    const char *raw_msg = (text && text[0] != '\0') ? text : default_msg;
    int is_std_on = (is_on && strcmp(raw_msg, "GameDiary Tracker ON") == 0);
    int is_std_off = (!is_on && strcmp(raw_msg, "GameDiary Tracker OFF") == 0);
    int is_error = (!is_on && !is_std_off);

    s_is_error_banner = is_error;

    /* Sanitize and bound message length within BANNER_WIDTH_MAX <= TEX_WIDTH */
    char clean_msg[32];
    int max_chars = (BANNER_WIDTH_MAX - BANNER_TEXT_X - 4) / 8;
    if (max_chars > (int)sizeof(clean_msg) - 1) {
        max_chars = (int)sizeof(clean_msg) - 1;
    }
    int len = 0;
    while (raw_msg[len] != '\0' && len < max_chars) {
        unsigned char uch = (unsigned char)raw_msg[len];
        clean_msg[len++] = (uch < 0x20U || uch > 0x7EU) ? '?' : (char)uch;
    }
    clean_msg[len] = '\0';
    memcpy(s_active_text, clean_msg, (size_t)(len + 1));

    int banner_w = BANNER_WIDTH_BASE;
    if (!is_std_on && !is_std_off) {
        int needed_w = BANNER_TEXT_X + (len * 8) + BANNER_RIGHT_PAD;
        if (needed_w > banner_w) {
            banner_w = (needed_w <= BANNER_WIDTH_MAX) ? needed_w : BANNER_WIDTH_MAX;
        }
    }
    s_banner_width = banner_w;

    /* Modern Semi-Transparent Dark Glass Theme */
    u32 bg_color     = MAKE_ABGR(22, 22, 24, 210);   /* Dark Charcoal (~82% opacity) */
    u32 border_color = MAKE_ABGR(60, 64, 72, 255);   /* Fine Subtle Slate Border */
    u32 accent_color;
    if (is_error) {
        accent_color = MAKE_ABGR(255, 179, 0, 255);  /* Vivid Amber (#FFB300) for errors */
    } else if (is_on) {
        accent_color = MAKE_ABGR(0, 230, 118, 255);  /* Vivid Emerald Green (#00E676) */
    } else {
        accent_color = MAKE_ABGR(255, 82, 82, 255);  /* Vivid Crimson Red (#FF5252) */
    }

    u32 text_prefix_col = MAKE_ABGR(192, 196, 204, 255); /* Light Silver (#C0C4CC) */
    u32 text_title_col  = MAKE_ABGR(255, 255, 255, 255); /* Pure White (#FFFFFF) */

    /* 1. Background Fill with 2px Rounded Corners */
    for (int y = 0; y < BANNER_HEIGHT; y++) {
        for (int x = 0; x < banner_w; x++) {
            if ((x == 0 && (y == 0 || y == 1 || y == BANNER_HEIGHT - 1 || y == BANNER_HEIGHT - 2)) ||
                (x == 1 && (y == 0 || y == BANNER_HEIGHT - 1)) ||
                (x == banner_w - 1 && (y == 0 || y == 1 || y == BANNER_HEIGHT - 1 || y == BANNER_HEIGHT - 2)) ||
                (x == banner_w - 2 && (y == 0 || y == BANNER_HEIGHT - 1))) {
                continue; /* Transparent corner pixels */
            }
            s_toast_texture[y * TEX_WIDTH + x] = bg_color;
        }
    }

    /* 2. Perimeter Borders */
    for (int x = 2; x < banner_w - 2; x++) {
        s_toast_texture[0 * TEX_WIDTH + x] = border_color;
        s_toast_texture[(BANNER_HEIGHT - 1) * TEX_WIDTH + x] = border_color;
    }
    for (int y = 2; y < BANNER_HEIGHT - 2; y++) {
        s_toast_texture[y * TEX_WIDTH + 0] = border_color;
        s_toast_texture[y * TEX_WIDTH + (banner_w - 1)] = border_color;
    }
    s_toast_texture[1 * TEX_WIDTH + 1] = border_color;
    s_toast_texture[1 * TEX_WIDTH + (banner_w - 2)] = border_color;
    s_toast_texture[(BANNER_HEIGHT - 2) * TEX_WIDTH + 1] = border_color;
    s_toast_texture[(BANNER_HEIGHT - 2) * TEX_WIDTH + (banner_w - 2)] = border_color;

    /* 3. Left Status Indicator Pill (x: 8..11, y: 4..17, 4px wide, 14px high) */
    for (int y = 4; y < 18; y++) {
        for (int x = 8; x < 12; x++) {
            if ((y == 4 || y == 17) && (x == 8 || x == 11)) continue; /* Rounded pill tips */
            s_toast_texture[y * TEX_WIDTH + x] = accent_color;
        }
    }

    /* 4. Notification Text with Hierarchy & Strict Texture Bounds */
    int tx = BANNER_TEXT_X;
    int ty = BANNER_TEXT_Y; /* Vertically centered: (22 - 8) / 2 = 7 */
    int has_gd_prefix = (strncmp(clean_msg, "GameDiary ", 10) == 0);

    for (int i = 0; clean_msg[i] != '\0'; i++) {
        if (tx + 8 > banner_w - 4 || tx + 8 > TEX_WIDTH) {
            break;
        }
        char c = clean_msg[i];
        const u8 *glyph = &s_font[(c - 0x20) * 8];

        u32 col;
        if (is_std_on || is_std_off) {
            if (i < 10) {
                col = text_prefix_col;       /* "GameDiary " */
            } else if (i < 18) {
                col = text_title_col;        /* "Tracker " */
            } else {
                col = accent_color;          /* "ON" or "OFF" */
            }
        } else if (is_error) {
            if (has_gd_prefix && i < 12 && strncmp(clean_msg, "GameDiary - ", 12) == 0) {
                col = (i < 10) ? text_prefix_col : text_title_col;
            } else {
                col = accent_color;
            }
        } else {
            col = (has_gd_prefix && i < 10) ? text_prefix_col : text_title_col;
        }

        for (int row = 0; row < 8; row++) {
            u8 bits = glyph[row];
            for (int bit_col = 0; bit_col < 8; bit_col++) {
                if (bits & (0x80 >> bit_col)) {
                    s_toast_texture[(ty + row) * TEX_WIDTH + (tx + bit_col)] = col;
                }
            }
        }
        tx += 8;
    }

#ifndef TESTING
    sceKernelDcacheWritebackRange(s_toast_texture, sizeof(s_toast_texture));
#endif
}

#ifndef TESTING
static SceUID s_osd_log_sema = -1;
#endif

static void osd_log(const char *msg) {
    if (!msg) return;
    ppsspp_send_debug_output(msg, (int)strlen(msg));
#ifndef TESTING
    if (s_osd_log_sema >= 0) {
        sceKernelWaitSema(s_osd_log_sema, 1, NULL);
    }
    SceUID fd = sceIoOpen("ms0:/PSP/COMMON/GameDiary/tracker.log", PSP_O_WRONLY | PSP_O_CREAT | PSP_O_APPEND, 0777);
    if (fd >= 0) {
        sceIoWrite(fd, msg, strlen(msg));
        sceIoClose(fd);
    }
    SceUID fd2 = sceIoOpen("ms0:/PSP/ge_overlay.log", PSP_O_WRONLY | PSP_O_CREAT | PSP_O_APPEND, 0777);
    if (fd2 >= 0) {
        sceIoWrite(fd2, msg, strlen(msg));
        sceIoClose(fd2);
    }
    if (s_osd_log_sema >= 0) {
        sceKernelSignalSema(s_osd_log_sema, 1);
    }
#endif
}

static int osd_lock_poll(void) {
    if (s_osd_sema < 0) {
        if (!s_sema_fail_logged) {
            s_sema_fail_logged = 1;
            osd_log("[GameDiaryPPSSPP OSD] Error: s_osd_sema unavailable; OSD operations skipped.\n");
        }
        return 0;
    }
    return (sceKernelPollSema(s_osd_sema, 1) == 0) ? 1 : 0;
}

static void osd_unlock(void) {
    if (s_osd_sema >= 0) {
        sceKernelSignalSema(s_osd_sema, 1);
    }
}

static void osd_update_clock_locked(u32 now_ms) {
    if (!s_prev_now_ms_set) {
        s_prev_now_ms = now_ms;
        s_prev_now_ms_set = 1;
        return;
    }

    if (now_ms >= s_prev_now_ms) {
        u32 d_ms = now_ms - s_prev_now_ms;
        if (d_ms <= MAX_PLAUSIBLE_STEP_MS) {
            s_osd_clock_us += (u64)d_ms * 1000ULL;
        }
        s_prev_now_ms = now_ms;
    } else if (s_prev_now_ms >= WRAP_HIGH_MS && now_ms <= WRAP_LOW_MS) {
        u64 d_ms = (0x100000000ULL - (u64)s_prev_now_ms) + (u64)now_ms;
        if (d_ms <= (u64)MAX_PLAUSIBLE_STEP_MS) {
            s_osd_clock_us += d_ms * 1000ULL;
        }
        s_prev_now_ms = now_ms;
    } else {
        /* Rollback / clock re-anchor: never subtract unsigned to jump days */
        s_prev_now_ms = now_ms;
    }
}

void osd_notification_init(void) {
    if (s_osd_sema < 0) {
        s_osd_sema = sceKernelCreateSema("osd_render_sema", 0, 1, 1, NULL);
    }
#ifndef TESTING
    if (s_osd_log_sema < 0) {
        s_osd_log_sema = sceKernelCreateSema("osd_log_sema", 0, 1, 1, NULL);
    }
#endif
    s_active = 0;
    s_is_on = 1;
    s_banner_width = BANNER_WIDTH_BASE;
    s_is_error_banner = 0;
    snprintf(s_active_text, sizeof(s_active_text), "GameDiary Tracker ON");
    s_prev_now_ms = 0;
    s_prev_now_ms_set = 0;
    s_osd_clock_us = 0;
    s_request_time_us = 0;
    s_request_time_set = 0;
    s_first_draw_time_us = 0;
    s_last_frame_us = 0;
    s_first_draw_done = 0;
    s_prev_render_valid = 0;
    s_active_rendered_us = 0;
    s_rendered_frames = 0;
    s_seq_id = 0;
    s_hook_count = 0;
    s_last_hook_real_us = 0;
    s_fallback_active = 0;
    s_ge_draws = 0;
    s_cpu_draws = 0;
    s_sema_fail_logged = 0;
}

void osd_notification_shutdown(void) {
    if (osd_lock_poll()) {
        s_active = 0;
        s_fallback_active = 0;
        osd_unlock();
    } else {
        s_active = 0;
        s_fallback_active = 0;
    }
    if (s_osd_sema >= 0) {
        sceKernelDeleteSema(s_osd_sema);
        s_osd_sema = -1;
    }
#ifndef TESTING
    if (s_osd_log_sema >= 0) {
        sceKernelDeleteSema(s_osd_log_sema);
        s_osd_log_sema = -1;
    }
#endif
}

void osd_notification_set_real_time_ms(u32 now_ms) {
    if (!osd_lock_poll()) return;
    osd_update_clock_locked(now_ms);
    osd_unlock();
}

void osd_notification_on_time_discontinuity(u32 now_ms) {
    if (!osd_lock_poll()) return;
    s_prev_now_ms = now_ms;
    s_prev_now_ms_set = 1;
    s_last_frame_us = s_osd_clock_us;
    s_prev_render_valid = 0;
    if (s_active) {
        s_last_hook_real_us = s_osd_clock_us;
    }
    osd_unlock();
}

int osd_notification_is_banner_pending(void) {
    if (!osd_lock_poll()) return 0;
    int active = s_active;
    osd_unlock();
    return active;
}

void osd_notification_show(const char *text, int is_on) {
    if (!osd_lock_poll()) return;

    prepare_toast_texture(text, is_on);
    s_is_on = is_on;
    s_seq_id++;
    s_request_time_us = s_osd_clock_us;
    s_request_time_set = 1;
    s_last_hook_real_us = s_osd_clock_us;
    s_first_draw_time_us = 0;
    s_last_frame_us = 0;
    s_first_draw_done = 0;
    s_prev_render_valid = 0;
    s_active_rendered_us = 0;
    s_rendered_frames = 0;
    s_fallback_active = 0;
    s_active = 1;

    const char *state_tag = s_is_error_banner ? "ERR" : (is_on ? "ON" : "OFF");
    u32 seq_copy = s_seq_id;
    u64 req_copy = s_request_time_us;
    int bw_copy = s_banner_width;
    char text_copy[32];
    memcpy(text_copy, s_active_text, sizeof(text_copy));
    osd_unlock();

    char dbg[224];
    snprintf(dbg, sizeof(dbg),
        "[OSD_TRIGGER #%u] %s at %llu\n"
        "[NOTIF_EVENT #%u] state=%s banner=(%d,%d %dx%d)\n",
        (unsigned int)seq_copy, text_copy, (unsigned long long)req_copy,
        (unsigned int)seq_copy, state_tag, BANNER_TARGET_X, BANNER_TARGET_Y, bw_copy, BANNER_HEIGHT);
    osd_log(dbg);
}

static int osd_check_hard_ceiling_locked(u64 now_us) {
    if (!s_active) return 0;

    if (s_request_time_set && now_us >= s_request_time_us &&
        (now_us - s_request_time_us) >= BANNER_MAX_WALLCLOCK_US) {
        s_active = 0;
        s_fallback_active = 0;
        s_prev_render_valid = 0;
        char exp_buf[128];
        snprintf(exp_buf, sizeof(exp_buf),
                 "[OSD_EXPIRED #%u] Hard ceiling expired (wallclock=%llu us, active=%llu us, frames=%u)\n",
                 (unsigned int)s_seq_id, (unsigned long long)(now_us - s_request_time_us),
                 (unsigned long long)s_active_rendered_us, (unsigned int)s_rendered_frames);
        osd_log(exp_buf);
        return 0;
    }

    return 1;
}

static u64 osd_compute_step_us_locked(u64 now_us, int from_hook) {
    if (now_us <= s_last_frame_us) {
        return 0ULL;
    }
    u64 frame_delta = now_us - s_last_frame_us;

    if (from_hook) {
        if (frame_delta > FRAME_GAP_MAX_US) {
            char gap_buf[128];
            snprintf(gap_buf, sizeof(gap_buf),
                     "[OSD_GAP_CLAMP #%u] Gap %llu us clamped to %llu us (splash pause detected)\n",
                     (unsigned int)s_seq_id, (unsigned long long)frame_delta, (unsigned long long)FRAME_NOMINAL_US);
            osd_log(gap_buf);
            return FRAME_NOMINAL_US;
        }
        return frame_delta;
    }

    /* Fallback path:
     * - 0 <= delta <= 400000 us: full credit
     * - 400000 < delta <= 1500000 us: partial discard (credit capped at 400000 us, no debt bank)
     * - delta > 1500000 us: integral discard (credit 0 us; continuity reanchored at confirmed render) */
    if (frame_delta > FALLBACK_FREEZE_GAP_US) {
        return 0ULL;
    }
    if (frame_delta > FALLBACK_STEP_CAP_US) {
        return FALLBACK_STEP_CAP_US;
    }
    return frame_delta;
}

static void osd_commit_rendered_frame_locked(u64 now_us, int from_hook, int rendered) {
    if (!s_active) return;

    if (!rendered) {
        s_prev_render_valid = 0;
        if (s_first_draw_done) {
            s_last_frame_us = now_us;
        }
        return;
    }

    if (!s_first_draw_done) {
        s_first_draw_done = 1;
        s_first_draw_time_us = now_us;
        s_last_frame_us = now_us;
        s_prev_render_valid = 1;
        s_active_rendered_us = 0;
        s_rendered_frames = 1;
        char fbuf[128];
        snprintf(fbuf, sizeof(fbuf),
                 "[OSD_FIRST_DRAW #%u] First render at %llu us (latency from trigger: %llu us)\n",
                 (unsigned int)s_seq_id, (unsigned long long)now_us,
                 (unsigned long long)((now_us >= s_request_time_us) ? (now_us - s_request_time_us) : 0ULL));
        osd_log(fbuf);
        return;
    }

    if (!s_prev_render_valid) {
        /* Recovery render after a failed/invalid frame or clock discontinuity: reanchor only */
        s_last_frame_us = now_us;
        s_prev_render_valid = 1;
        s_rendered_frames++;
        return;
    }

    s_active_rendered_us += osd_compute_step_us_locked(now_us, from_hook);
    s_last_frame_us = now_us;
    s_rendered_frames++;

    if (s_active_rendered_us >= BANNER_DURATION_US) {
        s_active = 0;
        s_fallback_active = 0;
        s_prev_render_valid = 0;
        char exp_buf[128];
        snprintf(exp_buf, sizeof(exp_buf),
                 "[OSD_EXPIRED #%u] Visible duration complete (wallclock=%llu us, active=%llu us, frames=%u, GE:%u, CPU:%u)\n",
                 (unsigned int)s_seq_id,
                 (unsigned long long)((now_us >= s_request_time_us) ? (now_us - s_request_time_us) : 0ULL),
                 (unsigned long long)s_active_rendered_us, (unsigned int)s_rendered_frames,
                 (unsigned int)s_ge_draws, (unsigned int)s_cpu_draws);
        osd_log(exp_buf);
    }
}

int osd_notification_should_use_fallback(u32 now_ms) {
    if (!osd_lock_poll()) return 0;
    osd_update_clock_locked(now_ms);
    if (!s_active) {
        s_fallback_active = 0;
        osd_unlock();
        return 0;
    }
    if (!s_hook_installed) {
        s_fallback_active = 1;
    } else if (s_osd_clock_us >= s_last_hook_real_us &&
               (s_osd_clock_us - s_last_hook_real_us) >= HOOK_STALE_TIMEOUT_US) {
        s_fallback_active = 1;
    }
    int use_fb = s_fallback_active;
    osd_unlock();
    return use_fb;
}

int osd_notification_is_active(u32 now_ms) {
    if (!osd_lock_poll()) return 0;
    osd_update_clock_locked(now_ms);
    int active = osd_check_hard_ceiling_locked(s_osd_clock_us);
    osd_unlock();
    return active;
}

/* 32-bit Alpha Blending Helper for CPU rendering */
static inline u32 blend_rgba8888(u32 src, u32 dst) {
    u32 a = (src >> 24) & 0xFF;
    u32 inv_a = 255 - a;

    u32 sr = src & 0xFF;
    u32 sg = (src >> 8) & 0xFF;
    u32 sb = (src >> 16) & 0xFF;

    u32 dr = dst & 0xFF;
    u32 dg = (dst >> 8) & 0xFF;
    u32 db = (dst >> 16) & 0xFF;

    u32 r = (sr * a + dr * inv_a) / 255;
    u32 g = (sg * a + dg * inv_a) / 255;
    u32 b = (sb * a + db * inv_a) / 255;

    return r | (g << 8) | (b << 16) | 0xFF000000;
}

static inline u16 abgr8888_to_565(u32 color) {
    u32 r = color & 0xFF;
    u32 g = (color >> 8) & 0xFF;
    u32 b = (color >> 16) & 0xFF;
    return (u16)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
}

static inline u16 abgr8888_to_5551(u32 color) {
    u32 r = color & 0xFF;
    u32 g = (color >> 8) & 0xFF;
    u32 b = (color >> 16) & 0xFF;
    u32 a = (color >> 24) ? 0x8000 : 0;
    return (u16)(a | ((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3));
}

static inline u16 abgr8888_to_4444(u32 color) {
    u32 r = color & 0xFF;
    u32 g = (color >> 8) & 0xFF;
    u32 b = (color >> 16) & 0xFF;
    u32 a = (color >> 24) & 0xF;
    return (u16)((a << 12) | ((r >> 4) << 8) | ((g >> 4) << 4) | (b >> 4));
}

/* CPU Render Path (for RAM framebuffers, e.g. GTA VCS & testing) */
static int render_toast_cpu(void *topaddr, int linesize, int pixelformat) {
    if (!topaddr || linesize < 480) return 0;

    /* Bottom-left position: X = 14, Y = 236 */
    int disp_w = (linesize >= 480) ? 480 : linesize;
    int bx = BANNER_TARGET_X;
    int by = BANNER_TARGET_Y;
    int bw = s_banner_width;
    if (bw < BANNER_WIDTH_BASE || bw > BANNER_WIDTH_MAX) bw = BANNER_WIDTH_BASE;

    if (disp_w < bw || bx < 0 || bx + bw > linesize || by + BANNER_HEIGHT > SCREEN_HEIGHT) return 0;

    int drawn = 0;
    if (pixelformat == 3 || pixelformat == PSP_DISPLAY_PIXEL_FORMAT_8888) {
        u32 *fb = (u32 *)topaddr;
        for (int y = 0; y < BANNER_HEIGHT; y++) {
            u32 *dst_row = &fb[(by + y) * linesize + bx];
            const u32 *src_row = &s_toast_texture[y * TEX_WIDTH];
            for (int x = 0; x < bw; x++) {
                u32 src = src_row[x];
                u32 a = (src >> 24) & 0xFF;
                if (a == 0) continue;
                if (a == 255) {
                    dst_row[x] = src;
                } else {
                    dst_row[x] = blend_rgba8888(src, dst_row[x]);
                }
            }
        }
#ifndef TESTING
        sceKernelDcacheWritebackRange(&fb[by * linesize], linesize * BANNER_HEIGHT * sizeof(u32));
#endif
        drawn = 1;
    } else if (pixelformat == 0 || pixelformat == PSP_DISPLAY_PIXEL_FORMAT_565) {
        u16 *fb16 = (u16 *)topaddr;
        for (int y = 0; y < BANNER_HEIGHT; y++) {
            u16 *dst_row = &fb16[(by + y) * linesize + bx];
            const u32 *src_row = &s_toast_texture[y * TEX_WIDTH];
            for (int x = 0; x < bw; x++) {
                u32 src = src_row[x];
                if (((src >> 24) & 0xFF) == 0) continue;
                dst_row[x] = abgr8888_to_565(src);
            }
        }
#ifndef TESTING
        sceKernelDcacheWritebackRange(&fb16[by * linesize], linesize * BANNER_HEIGHT * sizeof(u16));
#endif
        drawn = 1;
    } else if (pixelformat == 1 || pixelformat == PSP_DISPLAY_PIXEL_FORMAT_5551) {
        u16 *fb16 = (u16 *)topaddr;
        for (int y = 0; y < BANNER_HEIGHT; y++) {
            u16 *dst_row = &fb16[(by + y) * linesize + bx];
            const u32 *src_row = &s_toast_texture[y * TEX_WIDTH];
            for (int x = 0; x < bw; x++) {
                u32 src = src_row[x];
                if (((src >> 24) & 0xFF) == 0) continue;
                dst_row[x] = abgr8888_to_5551(src);
            }
        }
#ifndef TESTING
        sceKernelDcacheWritebackRange(&fb16[by * linesize], linesize * BANNER_HEIGHT * sizeof(u16));
#endif
        drawn = 1;
    } else if (pixelformat == 2 || pixelformat == PSP_DISPLAY_PIXEL_FORMAT_4444) {
        u16 *fb16 = (u16 *)topaddr;
        for (int y = 0; y < BANNER_HEIGHT; y++) {
            u16 *dst_row = &fb16[(by + y) * linesize + bx];
            const u32 *src_row = &s_toast_texture[y * TEX_WIDTH];
            for (int x = 0; x < bw; x++) {
                u32 src = src_row[x];
                if (((src >> 24) & 0xFF) == 0) continue;
                dst_row[x] = abgr8888_to_4444(src);
            }
        }
#ifndef TESTING
        sceKernelDcacheWritebackRange(&fb16[by * linesize], linesize * BANNER_HEIGHT * sizeof(u16));
#endif
        drawn = 1;
    }

    if (!drawn) {
        return 0;
    }

    u32 cnum = ++s_cpu_draws;
    if (cnum <= 5 || (cnum % 30) == 0) {
        char cbuf[160];
        snprintf(cbuf, sizeof(cbuf), "[CPU_DRAW #%u] fb=%p lsize=%d fmt=%d\n",
                 (unsigned int)cnum, topaddr, linesize, pixelformat);
        osd_log(cbuf);
    }
    return 1;
}

/* GE Render Path (for VRAM framebuffers / GPU FBO, e.g. SDLPoP) */
static int render_toast_ge(void *topaddr, int linesize, int pixelformat) {
    if (!topaddr) return 0;

    /* Bottom-left position: X = 14, Y = 236 */
    int disp_w = (linesize >= 480) ? 480 : linesize;
    int bx = BANNER_TARGET_X;
    int by = BANNER_TARGET_Y;
    int bw = s_banner_width;
    if (bw < BANNER_WIDTH_BASE || bw > BANNER_WIDTH_MAX) bw = BANNER_WIDTH_BASE;

    if (disp_w < bw || bx < 0 || bx + bw > linesize || by + BANNER_HEIGHT > SCREEN_HEIGHT) {
        return 0;
    }

    u32 dnum = s_ge_draws + 1U;

    /* 1. Sincronização prévia do pipeline gráfico do jogo */
    int draw_sync_res = sceGeDrawSync(0);
    if (draw_sync_res < 0) {
        char errbuf[128];
        snprintf(errbuf, sizeof(errbuf), "[GE_DRAW_ERR #%u] res=0x%08X\n",
                 (unsigned int)dnum, (unsigned int)draw_sync_res);
        osd_log(errbuf);
        return 0;
    }

    /* 2. Setup dos vértices centralizados */
    s_vertices[0].u = 0.0f;
    s_vertices[0].v = 0.0f;
    s_vertices[0].color = 0xFFFFFFFF;
    s_vertices[0].x = (float)bx;
    s_vertices[0].y = (float)by;
    s_vertices[0].z = 0.0f;

    s_vertices[1].u = (float)bw;
    s_vertices[1].v = (float)BANNER_HEIGHT;
    s_vertices[1].color = 0xFFFFFFFF;
    s_vertices[1].x = (float)(bx + bw);
    s_vertices[1].y = (float)(by + BANNER_HEIGHT);
    s_vertices[1].z = 0.0f;

    int idx = 0;
    unsigned int fbp = ((unsigned int)(uintptr_t)topaddr) & 0x00FFFFFF;
    unsigned int fbw = (unsigned int)linesize;
    unsigned int taddr = (unsigned int)(uintptr_t)s_toast_texture;

    /* Framebuffer de destino */
    s_dlist[idx++] = GE_CMD(GE_CMD_FRAMEBUFPIXFORMAT, pixelformat & 0x03);
    s_dlist[idx++] = GE_CMD(GE_CMD_FRAMEBUFPTR, fbp);
    s_dlist[idx++] = GE_CMD(GE_CMD_FRAMEBUFWIDTH, (((unsigned int)(uintptr_t)topaddr >> 8) & 0x00FF0000) | (fbw & 0xFFFF));

    s_dlist[idx++] = GE_CMD(GE_CMD_OFFSETX, 0);
    s_dlist[idx++] = GE_CMD(GE_CMD_OFFSETY, 0);
    s_dlist[idx++] = GE_CMD(GE_CMD_OFFSETADDR, 0);

    s_dlist[idx++] = GE_CMD(GE_CMD_REGION1, 0);
    s_dlist[idx++] = GE_CMD(GE_CMD_REGION2, ((SCREEN_HEIGHT - 1) << 10) | (SCREEN_WIDTH - 1));
    s_dlist[idx++] = GE_CMD(GE_CMD_SCISSOR1, 0);
    s_dlist[idx++] = GE_CMD(GE_CMD_SCISSOR2, ((SCREEN_HEIGHT - 1) << 10) | (SCREEN_WIDTH - 1));

    /* Configuração de Textura 2D */
    s_dlist[idx++] = GE_CMD(GE_CMD_TEXTUREMAPENABLE, 1);
    s_dlist[idx++] = GE_CMD(GE_CMD_TEXMAPMODE, 0);   /* UV explícito padrão */
    s_dlist[idx++] = GE_CMD(GE_CMD_TEXSHADELS, 0);
    s_dlist[idx++] = GE_CMD(GE_CMD_TEXMODE, 0);
    s_dlist[idx++] = GE_CMD(GE_CMD_TEXFORMAT, 3);    /* GE_TFMT_8888 */
    s_dlist[idx++] = GE_CMD(GE_CMD_TEXSIZE0, (8 << 0) | (5 << 8)); /* 256 x 32 */
    s_dlist[idx++] = GE_CMD(GE_CMD_TEXBUFWIDTH0, (((taddr >> 8) & 0x00FF0000) | (TEX_WIDTH & 0xFFFF)));
    s_dlist[idx++] = GE_CMD(GE_CMD_TEXADDR0, taddr & 0x00FFFFFF);
    s_dlist[idx++] = GE_CMD(GE_CMD_TEXFILTER, 0);    /* Nearest */
    s_dlist[idx++] = GE_CMD(GE_CMD_TEXWRAP, 0x0101); /* Clamp S & T */
    s_dlist[idx++] = GE_CMD(GE_CMD_TEXFUNC, 0);      /* Modulate */
    s_dlist[idx++] = GE_CMD(GE_CMD_TEXFLUSH, 0);
    s_dlist[idx++] = GE_CMD(GE_CMD_TEXSYNC, 0);

    /* Blending Alfa */
    s_dlist[idx++] = GE_CMD(GE_CMD_ALPHABLENDENABLE, 1);
    s_dlist[idx++] = GE_CMD(GE_CMD_BLENDMODE, 0x32); /* SrcAlpha, InvSrcAlpha */

    /* Desativar estágios 3D */
    s_dlist[idx++] = GE_CMD(GE_CMD_LIGHTINGENABLE, 0);
    s_dlist[idx++] = GE_CMD(GE_CMD_CULLFACEENABLE, 0);
    s_dlist[idx++] = GE_CMD(GE_CMD_DEPTHCLAMPENABLE, 0);
    s_dlist[idx++] = GE_CMD(GE_CMD_FOGENABLE, 0);
    s_dlist[idx++] = GE_CMD(GE_CMD_DITHERENABLE, 0);

    /* Desativar Z-Test e Z-Write */
    s_dlist[idx++] = GE_CMD(GE_CMD_ZTESTENABLE, 0);
    s_dlist[idx++] = GE_CMD(GE_CMD_ZWRITEDISABLE, 1);
    s_dlist[idx++] = GE_CMD(GE_CMD_STENCILTESTENABLE, 0);
    s_dlist[idx++] = GE_CMD(GE_CMD_COLORTESTENABLE, 0);
    s_dlist[idx++] = GE_CMD(GE_CMD_ALPHATESTENABLE, 0);

    /* Vértices 2D em modo Through */
    s_dlist[idx++] = GE_CMD(GE_CMD_VERTEXTYPE, (1 << 23) | (3 << 0) | (7 << 2) | (3 << 7));
    unsigned int vaddr = (unsigned int)(uintptr_t)s_vertices;
    s_dlist[idx++] = GE_CMD(GE_CMD_BASE, (vaddr >> 8) & 0x000F0000);
    s_dlist[idx++] = GE_CMD(GE_CMD_VADDR, vaddr & 0x00FFFFFF);

    s_dlist[idx++] = GE_CMD(GE_CMD_PRIM, (GE_PRIM_RECTANGLES << 16) | 2);

    /* Reset profilático dos registradores antes de finalizar */
    s_dlist[idx++] = GE_CMD(GE_CMD_TEXTUREMAPENABLE, 0);
    s_dlist[idx++] = GE_CMD(GE_CMD_TEXADDR0, 0);
    s_dlist[idx++] = GE_CMD(GE_CMD_FINISH, 0);
    s_dlist[idx++] = GE_CMD(GE_CMD_END, 0);

    sceKernelDcacheWritebackRange(s_dlist, idx * sizeof(unsigned int));
    sceKernelDcacheWritebackRange(s_vertices, 2 * sizeof(TexturedVertex2D));

    /* Configuração de PspGeListArgs para contexto automático gerenciado pela GPU */
    s_ge_list_args.size = sizeof(PspGeListArgs);
    s_ge_list_args.context = &s_ge_context;
    s_ge_list_args.numStacks = 0;
    s_ge_list_args.stacks = NULL;

    /* Enfileirar display list com PspGeListArgs:
     * O PPSSPP salva o contexto ao iniciar a lista e restaura automaticamente no GE_CMD_END */
    int dlid = sceGeListEnQueue(s_dlist, NULL, 0, &s_ge_list_args);
    if (dlid < 0) {
        char errbuf[128];
        snprintf(errbuf, sizeof(errbuf), "[GE_ENQUEUE_ERR #%u] dlid=0x%08X\n",
                 (unsigned int)dnum, (unsigned int)dlid);
        osd_log(errbuf);
        return 0;
    }

    int sync_res = sceGeListSync(dlid, 0);
    if (sync_res < 0) {
        char errbuf[128];
        snprintf(errbuf, sizeof(errbuf), "[GE_SYNC_ERR #%u] sync=0x%08X dlid=%d\n",
                 (unsigned int)dnum, (unsigned int)sync_res, dlid);
        osd_log(errbuf);
        return 0;
    }

    s_ge_draws = dnum;
    if (dnum <= 5 || (dnum % 30) == 0) {
        char dbgbuf[192];
        snprintf(dbgbuf, sizeof(dbgbuf),
            "[GE_DRAW #%u] fb=%p dlid=%d sync=%d (auto-context restored)\n",
            (unsigned int)dnum, topaddr, dlid, sync_res);
        osd_log(dbgbuf);
    }
    return 1;
}

static int validate_framebuf_region(const void *topaddr, int linesize, int pixelformat, int bw, int *out_is_vram) {
    if (!topaddr || !out_is_vram) return 0;
    if (pixelformat < 0 || pixelformat > 3) return 0;
    if (linesize < 480 || linesize > MAX_FB_LINESIZE) return 0;
    if (bw < BANNER_WIDTH_BASE || bw > BANNER_WIDTH_MAX) return 0;
    if (BANNER_TARGET_X < 0 || BANNER_TARGET_Y < 0) return 0;
    if (BANNER_TARGET_X + bw > linesize || BANNER_TARGET_Y + BANNER_HEIGHT > SCREEN_HEIGHT) return 0;

    uintptr_t raw_addr = (uintptr_t)topaddr;
    u32 bpp = (pixelformat == 3) ? 4U : 2U;
    if ((raw_addr & (uintptr_t)(bpp - 1U)) != 0U) {
        return 0;
    }

    u64 last_pixel = (u64)(BANNER_TARGET_Y + BANNER_HEIGHT - 1) * (u64)linesize + (u64)(BANNER_TARGET_X + bw);
    u64 required_bytes = last_pixel * (u64)bpp;
    if (required_bytes == 0ULL) return 0;

#ifdef TESTING
    if (!s_test_enforce_psp_addr) {
        *out_is_vram = ((raw_addr >= 0x04000000ULL && raw_addr < 0x04800000ULL) ||
                        (raw_addr >= 0x44000000ULL && raw_addr < 0x44800000ULL)) ? 1 : 0;
        return 1;
    }
#endif

    if ((sizeof(uintptr_t) > 4 && (u64)raw_addr > 0xFFFFFFFFULL) || required_bytes > 0xFFFFFFFFULL) {
        return 0;
    }
    u64 end_addr = (u64)raw_addr + required_bytes;
    if (end_addr < (u64)raw_addr) {
        return 0;
    }

    if ((u64)raw_addr >= 0x04000000ULL && end_addr <= 0x04800000ULL) {
        *out_is_vram = 1;
        return 1;
    }
    if ((u64)raw_addr >= 0x44000000ULL && end_addr <= 0x44800000ULL) {
        *out_is_vram = 1;
        return 1;
    }
    if ((u64)raw_addr >= 0x08800000ULL && end_addr <= 0x0A000000ULL) {
        *out_is_vram = 0;
        return 1;
    }
    return 0;
}

static int osd_render_framebuf_locked(void *topaddr, int linesize, int pixelformat) {
    if (!s_active || !topaddr) return 0;

    int bw = s_banner_width;
    if (bw < BANNER_WIDTH_BASE || bw > BANNER_WIDTH_MAX) bw = BANNER_WIDTH_BASE;

    int is_vram = 0;
    if (!validate_framebuf_region(topaddr, linesize, pixelformat, bw, &is_vram)) {
        return 0;
    }

    if (is_vram) {
        return render_toast_ge(topaddr, linesize, pixelformat);
    }
    return render_toast_cpu(topaddr, linesize, pixelformat);
}

void osd_notification_render_framebuf(void *topaddr, int linesize, int pixelformat) {
    if (!osd_lock_poll()) return;
    (void)osd_render_framebuf_locked(topaddr, linesize, pixelformat);
    osd_unlock();
}

void osd_notification_render(u32 now_ms) {
    if (!osd_lock_poll()) return;

    osd_update_clock_locked(now_ms);
    if (!osd_check_hard_ceiling_locked(s_osd_clock_us)) {
        goto out_unlock;
    }
    if (s_hook_installed && !s_fallback_active) {
        goto out_unlock;
    }

    void *topaddr = NULL;
    int bufferwidth = 0;
    int pixelformat = 0;
    int res = sceDisplayGetFrameBuf(&topaddr, &bufferwidth, &pixelformat, PSP_DISPLAY_SETBUF_IMMEDIATE);
    int rendered = 0;
    if (res >= 0 && topaddr) {
        if (bufferwidth <= 0) bufferwidth = 512;
        rendered = osd_render_framebuf_locked(topaddr, bufferwidth, pixelformat);
    }
    osd_commit_rendered_frame_locked(s_osd_clock_us, 0, rendered);

out_unlock:
    osd_unlock();
}

/* Shared frame clock advancement for synthetic hook unit/homolog harnesses */
static int advance_hook_frame_clock(u64 now_us, int set_request_if_unset) {
    if (!s_active) return 0;
    if (set_request_if_unset && !s_request_time_set) {
        s_request_time_us = now_us;
        s_request_time_set = 1;
    }
    if (!osd_check_hard_ceiling_locked(now_us)) {
        return 0;
    }
    osd_commit_rendered_frame_locked(now_us, 1, 1);
    return s_active;
}

#ifdef B7_HOMOLOG_HARNESS
void osd_notification_homolog_feed_frame(u32 now_us) {
    if (!osd_lock_poll()) return;
    advance_hook_frame_clock((u64)now_us, 1);
    osd_unlock();
}
#endif

#ifndef TESTING
/* Intercepted Presentation Hook */
int hook_sceDisplaySetFrameBuf(void *topaddr, int linesize, int pixelformat, int sync) {
    if (osd_lock_poll()) {
        u32 hcount = ++s_hook_count;
        s_last_hook_real_us = s_osd_clock_us;
        s_fallback_active = 0;

        int active_snap = 0;
        u32 ge_snap = s_ge_draws;
        u32 cpu_snap = s_cpu_draws;
        u64 active_us_snap = s_active_rendered_us;

        if (osd_check_hard_ceiling_locked(s_osd_clock_us)) {
            int rendered = osd_render_framebuf_locked(topaddr, linesize, pixelformat);
            osd_commit_rendered_frame_locked(s_osd_clock_us, 1, rendered);
            active_snap = s_active;
            ge_snap = s_ge_draws;
            cpu_snap = s_cpu_draws;
            active_us_snap = s_active_rendered_us;
        }
        osd_unlock();

        if ((active_snap && (hcount <= 10 || (hcount % 30) == 0)) || hcount <= 20 || (hcount % 60) == 0) {
            char hbuf[160];
            snprintf(hbuf, sizeof(hbuf), "[HOOK #%u] fb=%p lsize=%d fmt=%d active=%d (GE:%u, CPU:%u, active_us=%llu)\n",
                     (unsigned int)hcount, topaddr, linesize, pixelformat, active_snap,
                     (unsigned int)ge_snap, (unsigned int)cpu_snap, (unsigned long long)active_us_snap);
            osd_log(hbuf);
        }
    }
    return sceDisplaySetFrameBuf(topaddr, linesize, pixelformat, sync);
}

/* Patch a stub in memory */
static int patch_stub(u32 *stub_code, const SceLibraryStubTable *stub_table, const char *source, const char *modname) {
    u32 stub_addr = (u32)(uintptr_t)stub_code;
    if (!is_stub_address_valid(stub_addr) || !verify_stub_entry_in_table(stub_table, stub_addr)) {
        return 0;
    }

    SceUID modid = sceKernelGetModuleIdByAddress((const void *)(uintptr_t)stub_addr);
    SceUID self_modid = sceKernelGetModuleIdByAddress((const void *)&osd_notification_init);
    if (modid < 0 || (self_modid >= 0 && modid == self_modid)) {
        return 0; /* Do not hook invalid/unloaded module or our own PRX */
    }

    s_orig_instr0 = stub_code[0];
    s_orig_instr1 = stub_code[1];
    s_hooked_stub_addr = stub_addr;
    s_hooked_stub_table_addr = (u32)(uintptr_t)stub_table;
    s_hooked_modid = modid;
    s_logged_jit_runblock = 0;

    u32 jump_target = (u32)(uintptr_t)hook_sceDisplaySetFrameBuf;
    s_jump_instr = 0x08000000U | ((jump_target >> 2) & 0x03FFFFFFU); /* MIPS 'j' */
    u32 nop_instr = 0x00000000U;                                     /* MIPS 'nop' */

    stub_code[0] = s_jump_instr;
    stub_code[1] = nop_instr;

    sceKernelDcacheWritebackInvalidateRange(stub_code, 8);
    sceKernelIcacheInvalidateRange((const void *)stub_code, 8);

    s_hook_installed = 1;

    char msg[192];
    snprintf(msg, sizeof(msg), "[GameDiaryPPSSPP OSD] Hooked sceDisplaySetFrameBuf in '%s' via %s at 0x%08X (modid=0x%08X)\n",
             modname, source, (unsigned int)s_hooked_stub_addr, (unsigned int)s_hooked_modid);
    osd_log(msg);

    return 1;
}

/* RAM search for sceDisplaySetFrameBuf NID (0x289D82FE) */
static int scan_and_hook_via_ram_search(void) {
    u32 *p = (u32 *)0x08800000;
    u32 *end = (u32 *)0x09800000;

    while (p < end) {
        if (*p == 0x289D82FEU) {
            u32 nid_addr = (u32)(uintptr_t)p;
            u32 *search = (u32 *)0x08800000;
            while (search < end) {
                if (*search >= 0x08800000U && *search < 0x0A000000U) {
                    const SceLibraryStubTable *stub = (const SceLibraryStubTable *)search;
                    if (validate_scedisplay_stub_table(stub)) {
                        u32 nidtable_addr = (u32)(uintptr_t)stub->nidtable;
                        u32 nid_end = nidtable_addr + ((u32)stub->stubcount * 4U);
                        if (nid_addr >= nidtable_addr && nid_addr < nid_end && ((nid_addr - nidtable_addr) & 3U) == 0) {
                            u32 f = (nid_addr - nidtable_addr) / 4U;
                            u32 stub_addr = (u32)(uintptr_t)stub->stubtable + (f * 8U);
                            if (is_stub_address_valid(stub_addr) &&
                                is_external_module_loaded_for_stub(stub_addr, (u32)(uintptr_t)stub, -1)) {
                                if (patch_stub((u32 *)(uintptr_t)stub_addr, stub, "RAMSearch", stub->libname)) {
                                    return 1;
                                }
                            }
                        }
                    }
                }
                search++;
            }
        }
        p++;
    }

    return 0;
}

int osd_notification_is_hook_installed(void) {
    if (!s_hook_installed || s_hooked_stub_addr == 0 || s_jump_instr == 0) {
        return 0;
    }
    if (!is_stub_address_valid(s_hooked_stub_addr) ||
        s_hooked_stub_table_addr == 0 ||
        !verify_stub_belongs_to_scedisplay(s_hooked_stub_addr)) {
        s_hook_installed = 0;
        return 0;
    }
    volatile u32 *stub_code = (volatile u32 *)(uintptr_t)s_hooked_stub_addr;
    u32 op0 = stub_code[0];
    u32 op1 = stub_code[1];

    /* Delay slot must strictly remain our MIPS nop (never HLE syscall 0x0038004C or foreign instruction) */
    if (op1 != 0x00000000U) {
        s_hook_installed = 0;
        return 0;
    }

    /* Exact MIPS 'j hook_sceDisplaySetFrameBuf' */
    if (op0 == s_jump_instr) {
        return 1;
    }

    /* PPSSPP JIT compiles [j hook; nop] block and places MIPS_EMUHACK_OPCODE | block_num (0x68xxxxxx) in stub_code[0] */
    if ((op0 & 0xFF000000U) == 0x68000000U) {
        if (!s_logged_jit_runblock) {
            s_logged_jit_runblock = 1;
            char jbuf[160];
            snprintf(jbuf, sizeof(jbuf),
                     "[GameDiaryPPSSPP OSD] Active JIT runblock 0x%08X wrapping hooked stub at 0x%08X\n",
                     (unsigned int)op0, (unsigned int)s_hooked_stub_addr);
            osd_log(jbuf);
        }
        return 1;
    }

    /* Unknown or modified opcode: reject and trigger validation */
    s_hook_installed = 0;
    return 0;
}

int osd_notification_install_hook(void) {
    /* If already verified installed and active, nothing to do */
    if (osd_notification_is_hook_installed()) {
        return OSD_HOOK_INSTALLED;
    }

    int is_recovery = (s_hooked_stub_addr != 0 && s_jump_instr != 0) ? 1 : 0;

    /* Case A: We already hooked a stub before, but it lost the jump instruction (Load State recovery) */
    if (is_recovery) {
        if (verify_stub_belongs_to_scedisplay(s_hooked_stub_addr)) {
            volatile u32 *stub_code = (volatile u32 *)(uintptr_t)s_hooked_stub_addr;
            u32 op0 = stub_code[0];
            u32 op1 = stub_code[1];

            /* Check if content matches original restored HLE syscall (pre-JIT jr ra, saved orig, or JIT emuhack + syscall) */
            if ((op0 == s_orig_instr0 && op1 == s_orig_instr1) ||
                (op1 == s_orig_instr1 && (op0 == 0x03E00008U || (op0 & 0xFF000000U) == 0x68000000U))) {
                /* Save latest restored instructions */
                s_orig_instr0 = op0;
                s_orig_instr1 = op1;
                s_logged_jit_runblock = 0;

                /* Safe to reinstall hook! */
                stub_code[0] = s_jump_instr;
                stub_code[1] = 0x00000000U;

                sceKernelDcacheWritebackInvalidateRange((void *)(uintptr_t)s_hooked_stub_addr, 8);
                sceKernelIcacheInvalidateRange((const void *)(uintptr_t)s_hooked_stub_addr, 8);

                s_hook_installed = 1;

                char msg[160];
                snprintf(msg, sizeof(msg),
                         "[GameDiaryPPSSPP OSD] Re-hooked sceDisplaySetFrameBuf at 0x%08X (Load State recovered)\n",
                         (unsigned int)s_hooked_stub_addr);
                osd_log(msg);
                return OSD_HOOK_RECOVERED;
            } else {
                char msg[192];
                snprintf(msg, sizeof(msg),
                         "[GameDiaryPPSSPP OSD] Warning: Stub at 0x%08X content mismatch (0x%08X 0x%08X vs orig 0x%08X 0x%08X); rescanning RAM\n",
                         (unsigned int)s_hooked_stub_addr, (unsigned int)op0, (unsigned int)op1,
                         (unsigned int)s_orig_instr0, (unsigned int)s_orig_instr1);
                osd_log(msg);
            }
        } else {
            char msg[160];
            snprintf(msg, sizeof(msg),
                     "[GameDiaryPPSSPP OSD] Warning: Stub at 0x%08X no longer valid in sceDisplay/loaded module; rescanning RAM\n",
                     (unsigned int)s_hooked_stub_addr);
            osd_log(msg);
        }
        /* Cached address is invalid or points to changed/unloaded module: clear and fall through to scan */
        s_hooked_stub_addr = 0;
        s_hooked_stub_table_addr = 0;
        s_hooked_modid = -1;
        s_orig_instr0 = 0;
        s_orig_instr1 = 0;
        s_jump_instr = 0;
        s_logged_jit_runblock = 0;
    }

    /* Case B: First time install or module reloaded: perform full RAM search */
    if (scan_and_hook_via_ram_search()) {
        return is_recovery ? OSD_HOOK_RECOVERED : OSD_HOOK_INSTALLED;
    }
    return OSD_HOOK_FAILED;
}
#else
static int s_test_prior_hook = 0;

void osd_notification_test_reset_hook(void) {
    s_hook_installed = 0;
    s_test_prior_hook = 0;
    s_fallback_active = 0;
    s_test_enforce_psp_addr = 0;
}

void osd_notification_test_simulate_hook_loss(void) {
    s_hook_installed = 0;
}

void osd_notification_test_set_enforce_psp_addr(int enforce) {
    s_test_enforce_psp_addr = enforce ? 1 : 0;
}

void osd_notification_test_simulate_hook_frame(void *topaddr, int linesize, int pixelformat) {
    if (!osd_lock_poll()) return;
    s_hook_count++;
    s_last_hook_real_us = s_osd_clock_us;
    s_fallback_active = 0;
    if (osd_check_hard_ceiling_locked(s_osd_clock_us)) {
        int rendered = osd_render_framebuf_locked(topaddr, linesize, pixelformat);
        osd_commit_rendered_frame_locked(s_osd_clock_us, 1, rendered);
    }
    osd_unlock();
}

int osd_notification_test_is_fallback_active(void) {
    return s_fallback_active;
}

u32 osd_notification_test_get_hook_count(void) {
    return s_hook_count;
}

u64 osd_notification_test_get_clock_us(void) {
    return s_osd_clock_us;
}

int osd_notification_test_get_is_on(void) {
    return s_is_on;
}

u32 osd_notification_test_get_seq_id(void) {
    return s_seq_id;
}

int osd_notification_is_hook_installed(void) {
    return s_hook_installed;
}

int osd_notification_install_hook(void) {
    if (s_hook_installed) {
        return OSD_HOOK_INSTALLED;
    }
    int is_recovery = s_test_prior_hook;
    s_hook_installed = 1;
    s_test_prior_hook = 1;
    return is_recovery ? OSD_HOOK_RECOVERED : OSD_HOOK_INSTALLED;
}

u32 osd_notification_test_get_rendered_frames(void) {
    return s_rendered_frames;
}

u32 osd_notification_test_get_active_rendered_us(void) {
    return (u32)s_active_rendered_us;
}

int osd_notification_test_get_first_draw_done(void) {
    return s_first_draw_done;
}

int osd_notification_test_get_prev_render_valid(void) {
    return s_prev_render_valid;
}

void osd_notification_test_feed_frame(u32 now_us) {
    if (!osd_lock_poll()) return;
    advance_hook_frame_clock((u64)now_us, 1);
    osd_unlock();
}

const char *osd_notification_test_get_text(void) {
    return s_active_text;
}

int osd_notification_test_get_banner_width(void) {
    return s_banner_width;
}

int osd_notification_test_is_error_banner(void) {
    return s_is_error_banner;
}
#endif
