/**
 * -------------------------------------------------------------
 *  GameDiary
 *  Playtime Tracking System for the PlayStation Portable (PSP)
 *
 *  Developed by OniMock
 *  © 2026 OniMock. All rights reserved.
 * -------------------------------------------------------------
 */

#include "app/render/qr_render.h"
#include "app/render/renderer.h"
#include "lib/qrcodegen/qrcodegen.h"
#include <pspgu.h>
#include <pspkernel.h>
#include <string.h>

#define QR_MAX_SUPPORTED_VERSION 10
#define QUIET_ZONE_MODULES 4

typedef struct {
    unsigned int color;
    float x, y, z;
} QrVertex;

static char s_cached_text[128] = {0};
static uint8_t s_cached_qrcode[qrcodegen_BUFFER_LEN_FOR_VERSION(QR_MAX_SUPPORTED_VERSION)];
static bool s_has_cache = false;

void qr_render_clear_cache(void) {
    s_cached_text[0] = '\0';
    s_has_cache = false;
}

bool qr_render_cache(const char* text) {
    if (!text || text[0] == '\0') {
        qr_render_clear_cache();
        return false;
    }

    // Already cached?
    if (s_has_cache && strncmp(s_cached_text, text, sizeof(s_cached_text)) == 0) {
        return true;
    }

    uint8_t tempBuffer[qrcodegen_BUFFER_LEN_FOR_VERSION(QR_MAX_SUPPORTED_VERSION)];
    bool ok = qrcodegen_encodeText(
        text,
        tempBuffer,
        s_cached_qrcode,
        qrcodegen_Ecc_LOW,
        qrcodegen_VERSION_MIN,
        QR_MAX_SUPPORTED_VERSION,
        qrcodegen_Mask_AUTO,
        true
    );

    if (!ok) {
        qr_render_clear_cache();
        return false;
    }

    strncpy(s_cached_text, text, sizeof(s_cached_text) - 1);
    s_cached_text[sizeof(s_cached_text) - 1] = '\0';
    s_has_cache = true;
    return true;
}

bool qr_render_draw(const char* text, int start_x, int start_y, int scale) {
    if (!text || text[0] == '\0' || scale <= 0) return false;

    // 1. Ensure the text is cached (encodes only if not already cached)
    if (!s_has_cache || strncmp(s_cached_text, text, sizeof(s_cached_text)) != 0) {
        if (!qr_render_cache(text)) {
            return false;
        }
    }

    int qr_modules = qrcodegen_getSize(s_cached_qrcode);
    int total_modules = qr_modules + (QUIET_ZONE_MODULES * 2);

    // Auto-adjust scale if rendering exceeds available display height (145px on PSP)
    int eff_scale = scale;
    while (eff_scale > 1 && (total_modules * eff_scale) > 145) {
        eff_scale--;
    }

    int total_px = total_modules * eff_scale;

    // 2. Count horizontal runs of black modules
    int rect_count = 1; // 1 for the solid white background card
    for (int y = 0; y < qr_modules; y++) {
        bool in_run = false;
        for (int x = 0; x < qr_modules; x++) {
            if (qrcodegen_getModule(s_cached_qrcode, x, y)) {
                if (!in_run) {
                    in_run = true;
                    rect_count++;
                }
            } else {
                in_run = false;
            }
        }
    }

    // 3. Allocate vertices for all rectangles in one single buffer
    int total_vertices = rect_count * 2;
    QrVertex* vertices = (QrVertex*)sceGuGetMemory(total_vertices * sizeof(QrVertex));
    if (!vertices) return false;

    int v_idx = 0;

    // Vertex 0 & 1: Solid white quiet zone card
    vertices[v_idx].color = 0xFFFFFFFF;
    vertices[v_idx].x = (float)start_x;
    vertices[v_idx].y = (float)start_y;
    vertices[v_idx].z = 0.0f;
    v_idx++;

    vertices[v_idx].color = 0xFFFFFFFF;
    vertices[v_idx].x = (float)(start_x + total_px);
    vertices[v_idx].y = (float)(start_y + total_px);
    vertices[v_idx].z = 0.0f;
    v_idx++;

    // Vertices 2+: Merged horizontal black bars
    for (int y = 0; y < qr_modules; y++) {
        int run_start = -1;
        for (int x = 0; x < qr_modules; x++) {
            if (qrcodegen_getModule(s_cached_qrcode, x, y)) {
                if (run_start == -1) {
                    run_start = x;
                }
            } else {
                if (run_start != -1) {
                    int run_len = x - run_start;
                    int mod_x = start_x + (run_start + QUIET_ZONE_MODULES) * eff_scale;
                    int mod_y = start_y + (y + QUIET_ZONE_MODULES) * eff_scale;
                    int mod_w = run_len * eff_scale;
                    int mod_h = eff_scale;

                    vertices[v_idx].color = 0xFF000000;
                    vertices[v_idx].x = (float)mod_x;
                    vertices[v_idx].y = (float)mod_y;
                    vertices[v_idx].z = 0.0f;
                    v_idx++;

                    vertices[v_idx].color = 0xFF000000;
                    vertices[v_idx].x = (float)(mod_x + mod_w);
                    vertices[v_idx].y = (float)(mod_y + mod_h);
                    vertices[v_idx].z = 0.0f;
                    v_idx++;

                    run_start = -1;
                }
            }
        }
        if (run_start != -1) {
            int run_len = qr_modules - run_start;
            int mod_x = start_x + (run_start + QUIET_ZONE_MODULES) * eff_scale;
            int mod_y = start_y + (y + QUIET_ZONE_MODULES) * eff_scale;
            int mod_w = run_len * eff_scale;
            int mod_h = eff_scale;

            vertices[v_idx].color = 0xFF000000;
            vertices[v_idx].x = (float)mod_x;
            vertices[v_idx].y = (float)mod_y;
            vertices[v_idx].z = 0.0f;
            v_idx++;

            vertices[v_idx].color = 0xFF000000;
            vertices[v_idx].x = (float)(mod_x + mod_w);
            vertices[v_idx].y = (float)(mod_y + mod_h);
            vertices[v_idx].z = 0.0f;
            v_idx++;

            run_start = -1;
        }
    }

    // 4. Issue a SINGLE draw call for the entire QR code
    sceGuDisable(GU_TEXTURE_2D);
    sceGuEnable(GU_BLEND);
    sceGuBlendFunc(GU_ADD, GU_SRC_ALPHA, GU_ONE_MINUS_SRC_ALPHA, 0, 0);
    sceGuDisable(GU_DEPTH_TEST);

    sceKernelDcacheWritebackRange(vertices, total_vertices * sizeof(QrVertex));
    sceGuDrawArray(GU_SPRITES, GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_2D, total_vertices, 0, vertices);

    sceGuEnable(GU_TEXTURE_2D);

    return true;
}
