/**
 * -------------------------------------------------------------
 *  GameDiary
 *  Playtime Tracking System for the PlayStation Portable (PSP)
 *
 *  Developed by OniMock
 *  © 2026 OniMock. All rights reserved.
 * -------------------------------------------------------------
 */

#ifndef GAMEDIARY_HTTP_CLIENT_H
#define GAMEDIARY_HTTP_CLIENT_H

#include <stddef.h>

/**
 * @file http_client.h
 * @brief Simple HTTP client fetching for version checking.
 *
 * Includes timeout limits and cancellation flags using purely `sceHttp`.
 */

// The URLs are injected via Makefile to avoid hardcoding secrets.
// Use: make VERSION_URL="\"http://worker/version.json\"" VERSION_FALLBACK_URL="\"http://vps/version.json\""
#ifndef VERSION_ENDPOINT
#define VERSION_ENDPOINT "http://psp.gamediary.onimock.com/version.json"
#endif

// Fallback endpoint in case the primary (Worker) endpoint fails
#ifndef VERSION_ENDPOINT_FALLBACK
#define VERSION_ENDPOINT_FALLBACK ""
#endif

// Backup upload endpoint on the VPS (HTTP standard port 80 via Nginx proxy to node :3050)
#ifndef BACKUP_UPLOAD_URL
#define BACKUP_UPLOAD_URL "http://api.gamediary.onimock.com/api/backup/upload"
#endif

// Set true to cancel any ongoing reading/establishing connection
extern volatile int g_http_cancel;

/**
 * @brief Fetches the version string from the endpoint.
 *
 * @param out_buf Buffer to store the response text.
 * @param buf_size Maximum capacity of the buffer.
 * @return 0 on success, negative value on error.
 */
int http_client_fetch_version(char* out_buf, size_t buf_size);

/**
 * @brief Uploads backup JSON payload to the VPS storage server.
 *
 * @param json_data Null-terminated JSON string containing backup data.
 * @param out_id Output buffer to receive the generated short backup ID.
 * @param id_buf_size Size of out_id buffer.
 * @param out_url Output buffer to receive the public import URL.
 * @param url_buf_size Size of out_url buffer.
 * @return 0 on success, negative value on error.
 */
int http_client_upload_backup(const char* json_data, char* out_id, size_t id_buf_size, char* out_url, size_t url_buf_size);

#endif // GAMEDIARY_HTTP_CLIENT_H
