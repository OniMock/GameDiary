/**
 * -------------------------------------------------------------
 *  GameDiary
 *  Playtime Tracking System for the PlayStation Portable (PSP)
 *
 *  Developed by OniMock
 *  © 2026 OniMock. All rights reserved.
 * -------------------------------------------------------------
 */

#ifndef GAMEDIARY_QR_RENDER_H
#define GAMEDIARY_QR_RENDER_H

#include <stdbool.h>

/**
 * @brief Pre-encodes and caches the QR code for a given text string.
 * Call this once when the URL is received so rendering is instant.
 *
 * @param text URL or text string to encode.
 * @return true on success, false on error or text too long.
 */
bool qr_render_cache(const char* text);

/**
 * @brief Clears any cached QR code data.
 */
void qr_render_clear_cache(void);

/**
 * @brief Renders a QR Code with a white quiet zone background using batched GPU drawing.
 * If text matches cached QR code, drawing uses zero CPU encoding time and a single draw call.
 *
 * @param text URL or text string to encode.
 * @param start_x Screen X coordinate for top-left of the QR card.
 * @param start_y Screen Y coordinate for top-left of the QR card.
 * @param scale Pixel multiplier per module (typically 3 on PSP display).
 * @return true on successful generation and blit, false on failure or text too long.
 */
bool qr_render_draw(const char* text, int start_x, int start_y, int scale);

#endif // GAMEDIARY_QR_RENDER_H
