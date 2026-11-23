/**
 * -------------------------------------------------------------
 *  GameDiary
 *  Playtime Tracking System for the PlayStation Portable (PSP)
 *
 *  Developed by OniMock
 *  © 2026 OniMock. All rights reserved.
 * -------------------------------------------------------------
 */

#include "app/network/http_client.h"
#include "common/debug.h"
#include "cJSON/cJSON.h"
#include <curl/curl.h>
#include <pspkernel.h>
#include <string.h>

volatile int g_http_cancel = 0;

#define HTTP_MAX_RETRIES  2
#define HTTP_RETRY_DELAY  (500 * 1000) // 500ms in microseconds
#define HTTP_TIMEOUT_SEC  10

struct curl_memory {
    char *memory;
    size_t size;
    size_t max_size;
};

static size_t curl_write_cb(void *contents, size_t size, size_t nmemb, void *userp) {
    size_t realsize = size * nmemb;
    struct curl_memory *mem = (struct curl_memory *)userp;

    if (g_http_cancel) return 0; // Abort transfer

    if (mem->size + realsize >= mem->max_size - 1) {
        realsize = mem->max_size - 1 - mem->size;
    }

    if (realsize > 0) {
        memcpy(&(mem->memory[mem->size]), contents, realsize);
        mem->size += realsize;
        mem->memory[mem->size] = 0;
    }

    return size * nmemb; // Return requested size to continue
}

/* Use older progress callback since PSPSDK curl might be older, but match signature */
static int curl_progress_cb(void *clientp, double dltotal, double dlnow, double ultotal, double ulnow) {
    (void)clientp;
    (void)dltotal;
    (void)dlnow;
    (void)ultotal;
    (void)ulnow;
    if (g_http_cancel) return 1; // Non-zero aborts transfer
    return 0;
}

static int http_client_do_request(const char* url, char* out_buf, size_t buf_size) {
    if (!url || url[0] == '\0' || !out_buf || buf_size == 0) return -1;
    out_buf[0] = '\0';

    debug_log("HTTP", "Initializing curl request to %s...", url);
    CURL *curl = curl_easy_init();
    if (!curl) {
        debug_log("HTTP", "curl_easy_init failed!");
        return -1;
    }

    struct curl_memory chunk;
    chunk.memory = out_buf;
    chunk.size = 0;
    chunk.max_size = buf_size;

    if (curl) {
        curl_easy_setopt(curl, CURLOPT_URL, url);

        // PSP CA certs are usually missing or very old. Disable SSL verification.
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);

        // Required for PSP to prevent signals from crashing the app during DNS resolve
        curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);

        // Force IPv4 only (PSP network stack does not support IPv6, prevents hanging on AAAA records)
        curl_easy_setopt(curl, CURLOPT_IPRESOLVE, CURL_IPRESOLVE_V4);

        // PSP requires a custom User-Agent sometimes to pass basic firewalls
        curl_easy_setopt(curl, CURLOPT_USERAGENT, "GameDiary/0.1.1 (PSP)");

#ifdef GDIARY_DEBUG
        curl_easy_setopt(curl, CURLOPT_VERBOSE, 1L);
#endif

        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curl_write_cb);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, (void *)&chunk);

        // Progress callback for cancellation
        curl_easy_setopt(curl, CURLOPT_PROGRESSFUNCTION, curl_progress_cb);
        curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);

        // Timeout and safety
#ifdef GDIARY_PPSSPP_BUILD
        curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 10L);
#endif
        curl_easy_setopt(curl, CURLOPT_TIMEOUT, HTTP_TIMEOUT_SEC);
        curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    }

    debug_log("HTTP", "Sending request... (Timeout: %ds)", HTTP_TIMEOUT_SEC);
    CURLcode res = curl_easy_perform(curl);

    if (g_http_cancel) {
        debug_log("HTTP", "Request cancelled by user.");
        curl_easy_cleanup(curl);
        return -1;
    }

    int ret = -1;
    if (res != CURLE_OK) {
        debug_log("HTTP", "curl_easy_perform failed: %s (code %d)", curl_easy_strerror(res), (int)res);
    } else {
        long response_code = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &response_code);
        debug_log("HTTP", "Status Code: %ld", response_code);
        if (response_code == 200) {
            ret = 0;
            debug_log("HTTP", "Read %d bytes.", chunk.size);
        } else {
            debug_log("HTTP", "Non-200 OK status: %ld", response_code);
        }
    }

    curl_easy_cleanup(curl);
    return ret;
}

/**
 * @brief Attempts fetching from a specific URL with retry logic.
 */
static int http_client_fetch_from_url(const char* url, char* out_buf, size_t buf_size) {
    if (!url || url[0] == '\0') return -1;
    int ret = -1;

    for (int attempt = 0; attempt < HTTP_MAX_RETRIES; attempt++) {
        debug_log("HTTP", "Fetching [%s] Attempt %d of %d", url, attempt + 1, HTTP_MAX_RETRIES);

        ret = http_client_do_request(url, out_buf, buf_size);
        if (ret >= 0) break; // Success
        if (g_http_cancel) break; // User aborted

        debug_log("HTTP", "Attempt %d failed.", attempt + 1);
        if (attempt < HTTP_MAX_RETRIES - 1) {
            for (int delay = 0; delay < 5 && !g_http_cancel; delay++) { // Break down delay for responsive cancellation
                sceKernelDelayThread(HTTP_RETRY_DELAY / 5);
            }
        }
    }

    return ret;
}

int http_client_fetch_version(char* out_buf, size_t buf_size) {
    g_http_cancel = 0;
    int ret = -1;

    // 1. Attempt primary endpoint (Cloudflare Worker)
    if (strlen(VERSION_ENDPOINT) > 0) {
        debug_log("HTTP", "Attempting primary endpoint: %s", VERSION_ENDPOINT);
        ret = http_client_fetch_from_url(VERSION_ENDPOINT, out_buf, buf_size);
        if (ret >= 0 || g_http_cancel) {
            return ret;
        }
    }

    // 2. Fallback to secondary endpoint (VPS) if primary fails and not aborted by user
#if defined(VERSION_ENDPOINT_FALLBACK)
    if (strlen(VERSION_ENDPOINT_FALLBACK) > 0 && !g_http_cancel) {
        debug_log("HTTP", "Primary endpoint failed. Attempting fallback: %s", VERSION_ENDPOINT_FALLBACK);
        ret = http_client_fetch_from_url(VERSION_ENDPOINT_FALLBACK, out_buf, buf_size);
    }
#endif

    return ret;
}

int http_client_upload_backup(const char* json_data, char* out_id, size_t id_buf_size, char* out_url, size_t url_buf_size) {
    if (!json_data || json_data[0] == '\0' || !out_id || id_buf_size == 0 || !out_url || url_buf_size == 0) {
        return -1;
    }

    out_id[0] = '\0';
    out_url[0] = '\0';
    g_http_cancel = 0;

    debug_log("HTTP", "Initializing backup upload POST to %s...", BACKUP_UPLOAD_URL);

    CURL *curl = curl_easy_init();
    if (!curl) {
        debug_log("HTTP", "curl_easy_init failed for backup upload!");
        return -1;
    }

    // Static/stack response buffer: 2048 bytes is more than enough for { id, url, expiresInHours }
    char response_buf[2048];
    response_buf[0] = '\0';

    struct curl_memory chunk;
    chunk.memory = response_buf;
    chunk.size = 0;
    chunk.max_size = sizeof(response_buf);

    struct curl_slist *headers = NULL;
    headers = curl_slist_append(headers, "Content-Type: application/json");
    headers = curl_slist_append(headers, "Accept: application/json");

    curl_easy_setopt(curl, CURLOPT_URL, BACKUP_UPLOAD_URL);
    curl_easy_setopt(curl, CURLOPT_POST, 1L);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, json_data);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, (long)strlen(json_data));
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);

    // PSP SSL and networking settings
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_IPRESOLVE, CURL_IPRESOLVE_V4);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "GameDiary/0.1.1 (PSP)");
#ifdef GDIARY_PPSSPP_BUILD
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 10L);
#endif
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 15L);

    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curl_write_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, (void *)&chunk);
    curl_easy_setopt(curl, CURLOPT_PROGRESSFUNCTION, curl_progress_cb);
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);

    debug_log("HTTP", "Performing upload POST...");
    CURLcode res = curl_easy_perform(curl);

    if (headers) {
        curl_slist_free_all(headers);
    }

    if (g_http_cancel) {
        debug_log("HTTP", "Upload cancelled by user.");
        curl_easy_cleanup(curl);
        return -1;
    }

    if (res != CURLE_OK) {
        debug_log("HTTP", "curl_easy_perform POST failed: %s (code %d)", curl_easy_strerror(res), (int)res);
        curl_easy_cleanup(curl);
        return -2;
    }

    long response_code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &response_code);
    debug_log("HTTP", "Upload Status Code: %ld", response_code);
    curl_easy_cleanup(curl);

    if (response_code != 200 && response_code != 201) {
        debug_log("HTTP", "Non-200/201 response: %ld", response_code);
        return -3;
    }

    // Parse JSON response
    cJSON *root = cJSON_Parse(response_buf);
    if (!root) {
        debug_log("HTTP", "Failed to parse upload JSON response!");
        return -4;
    }

    cJSON *id_item = cJSON_GetObjectItemCaseSensitive(root, "id");
    cJSON *url_item = cJSON_GetObjectItemCaseSensitive(root, "url");

    if (cJSON_IsString(id_item) && id_item->valuestring &&
        cJSON_IsString(url_item) && url_item->valuestring) {
        strncpy(out_id, id_item->valuestring, id_buf_size - 1);
        out_id[id_buf_size - 1] = '\0';
        strncpy(out_url, url_item->valuestring, url_buf_size - 1);
        out_url[url_buf_size - 1] = '\0';
        debug_log("HTTP", "Backup upload succeeded! ID: %s, URL: %s", out_id, out_url);
        cJSON_Delete(root);
        return 0;
    }

    debug_log("HTTP", "Upload JSON missing id or url fields!");
    cJSON_Delete(root);
    return -5;
}
