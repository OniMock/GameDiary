/**
 * -------------------------------------------------------------
 *  GameDiary
 *  Playtime Tracking System for the PlayStation Portable (PSP)
 *
 *  Developed by OniMock
 *  © 2026 OniMock. All rights reserved.
 * -------------------------------------------------------------
 */

#include "app/data/data_backup.h"
#include "app/data/data_loader.h"
#include "common/db_schema.h"
#include "common/db_tx_recovery.h"
#include "common/utils.h"
#include "common/debug.h"
#include "cJSON/cJSON.h"

#include <pspkernel.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>



static u32 calculate_generic_checksum(const void *data, size_t len, size_t skip_offset) {
    u32 hash = 2166136261U; // FNV offset basis
    const unsigned char *p = (const unsigned char *)data;
    for (size_t i = 0; i < len; i++) {
        if (i >= skip_offset && i < skip_offset + sizeof(u32)) continue;
        hash ^= p[i];
        hash *= 16777619U; // FNV prime
    }
    return hash;
}

char* data_backup_create_json_string(void) {
    cJSON *root = cJSON_CreateObject();
    if (!root) return NULL;

    // Games
    cJSON *games_arr = cJSON_AddArrayToObject(root, "games");
    u32 game_count = data_get_game_count();
    GameStats *games = data_get_games();

    for (u32 i = 0; i < game_count; i++) {
        cJSON *g = cJSON_CreateObject();
        cJSON_AddStringToObject(g, "game_id", games[i].entry.game_id);
        cJSON_AddStringToObject(g, "name", games[i].entry.game_name);
        cJSON_AddStringToObject(g, "apitype", games[i].entry.apitype_str);
        cJSON_AddNumberToObject(g, "category", games[i].entry.category);
        cJSON_AddItemToArray(games_arr, g);
    }

    // Sessions
    cJSON *sessions_arr = cJSON_AddArrayToObject(root, "sessions");
    u32 session_count = data_get_session_count();
    SessionEntry *sessions = data_get_sessions();

    for (u32 i = 0; i < session_count; i++) {
        // Find game_id from uid
        const char *game_id = "UNKNOWN";
        for (u32 j = 0; j < game_count; j++) {
            if (games[j].entry.uid == sessions[i].game_uid) {
                game_id = games[j].entry.game_id;
                break;
            }
        }

        cJSON *s = cJSON_CreateObject();
        cJSON_AddStringToObject(s, "game_id", game_id);
        cJSON_AddNumberToObject(s, "duration", sessions[i].duration);
        cJSON_AddNumberToObject(s, "timestamp", sessions[i].timestamp);
        cJSON_AddItemToArray(sessions_arr, s);
    }

    char *json_str = cJSON_Print(root);
    cJSON_Delete(root);
    return json_str;
}

int data_backup_export(void) {
    char *json_str = data_backup_create_json_string();
    if (!json_str) return -2;

    char backup_path[256];
    snprintf(backup_path, sizeof(backup_path), "%s%s%s", utils_get_device_prefix(), GDIARY_BASE_DIR, BACKUP_JSON_FILENAME);

    SceUID fd = sceIoOpen(backup_path, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    if (fd < 0) {
        free(json_str);
        return -3;
    }

    sceIoWrite(fd, json_str, strlen(json_str));
    sceIoClose(fd);
    free(json_str);

    return 0;
}

// Helper struct for mapping game_id -> new_uid during import
typedef struct {
    char game_id[16];
    u32 uid;
} UidMap;

int data_backup_import(void) {
    char backup_path[256];
    snprintf(backup_path, sizeof(backup_path), "%s%s%s", utils_get_device_prefix(), GDIARY_BASE_DIR, BACKUP_JSON_FILENAME);

    SceUID fd = sceIoOpen(backup_path, PSP_O_RDONLY, 0777);
    if (fd < 0) return -1; // File not found

    SceOff size = sceIoLseek(fd, 0, PSP_SEEK_END);
    sceIoLseek(fd, 0, PSP_SEEK_SET);

    char *json_str = (char*)malloc(size + 1);
    if (!json_str) {
        sceIoClose(fd);
        return -2;
    }

    if (sceIoRead(fd, json_str, size) != size) {
        free(json_str);
        sceIoClose(fd);
        return -3;
    }
    json_str[size] = '\0';
    sceIoClose(fd);

    cJSON *root = cJSON_Parse(json_str);
    free(json_str);
    if (!root) return -4;

    cJSON *games_arr = cJSON_GetObjectItemCaseSensitive(root, "games");
    cJSON *sessions_arr = cJSON_GetObjectItemCaseSensitive(root, "sessions");

    if (!cJSON_IsArray(games_arr) || !cJSON_IsArray(sessions_arr)) {
        cJSON_Delete(root);
        return -5;
    }

    int game_count = cJSON_GetArraySize(games_arr);
    UidMap *map = NULL;
    if (game_count > 0) {
        map = (UidMap*)malloc(sizeof(UidMap) * game_count);
    }

    const char *prefix = utils_get_device_prefix();
    utils_ensure_storage_dirs(prefix);

    char db_dir[256];
    char journals_dir[280];
    snprintf(db_dir, sizeof(db_dir), "%s%s/%s", prefix, GDIARY_BASE_DIR, GDIARY_DB_DIR);
    snprintf(journals_dir, sizeof(journals_dir), "%s/journals", db_dir);

    /* PREFLIGHT: Reconcile any pending import/consolidation transaction before importing */
    if (db_tx_reconcile_pending(db_dir, journals_dir, NULL) < 0) {
        if (map) free(map);
        cJSON_Delete(root);
        return -6;
    }

    u32 target_gen = 0;
    if (db_tx_allocate_target_gen(db_dir, &target_gen) != DB_TX_OK) {
        if (map) free(map);
        cJSON_Delete(root);
        return -6;
    }

    ImportIntent intent;
    memset(&intent, 0, sizeof(intent));
    intent.target_gen_id = target_gen;

    /* SNAPSHOT_PRE: Back up existing games.dat + sessions.dat before staging */
    if (db_tx_snapshot_preimport(db_dir, &intent) != DB_TX_OK) {
        if (map) free(map);
        cJSON_Delete(root);
        return -6;
    }

    char games_tmp_path[280];
    char sessions_tmp_path[280];
    snprintf(games_tmp_path, sizeof(games_tmp_path), "%s/%s", db_dir, GAMES_IMPORT_TMP);
    snprintf(sessions_tmp_path, sizeof(sessions_tmp_path), "%s/%s", db_dir, SESSIONS_IMPORT_TMP);

    /* Build UID map & write games.import.tmp entries first (header finalized after sessions CRC) */
    SceUID g_fd = sceIoOpen(games_tmp_path, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    if (g_fd < 0) {
        g_fd = sceIoOpen(games_tmp_path, PSP_O_RDWR | PSP_O_CREAT, 0777);
    }
    if (g_fd < 0) {
        db_tx_abort_staging(db_dir);
        if (map) free(map);
        cJSON_Delete(root);
        return -6;
    }

    GameRegistryHeader h;
    memset(&h, 0, sizeof(GameRegistryHeader));
    h.magic = GAMEDIARY_MAGIC;
    h.version = DB_VERSION;
    h.num_entries = 0;
    h.next_uid = 1;

    int io_err = 0;
    if (sceIoWrite(g_fd, &h, sizeof(GameRegistryHeader)) != (int)sizeof(GameRegistryHeader)) {
        io_err = 1;
    }

    cJSON *g_item;
    int idx = 0;
    cJSON_ArrayForEach(g_item, games_arr) {
        if (io_err) break;
        cJSON *j_id = cJSON_GetObjectItemCaseSensitive(g_item, "game_id");
        cJSON *j_name = cJSON_GetObjectItemCaseSensitive(g_item, "name");
        cJSON *j_api = cJSON_GetObjectItemCaseSensitive(g_item, "apitype");
        cJSON *j_cat = cJSON_GetObjectItemCaseSensitive(g_item, "category");

        if (cJSON_IsString(j_id) && j_id->valuestring != NULL && j_id->valuestring[0] != '\0') {
            GameEntry entry;
            memset(&entry, 0, sizeof(GameEntry));
            entry.uid = h.next_uid++;

            snprintf(entry.game_id, sizeof(entry.game_id), "%s", j_id->valuestring);
            if (cJSON_IsString(j_name)) snprintf(entry.game_name, sizeof(entry.game_name), "%s", j_name->valuestring);
            if (cJSON_IsString(j_api)) snprintf(entry.apitype_str, sizeof(entry.apitype_str), "%s", j_api->valuestring);
            if (cJSON_IsNumber(j_cat)) entry.category = (u8)j_cat->valueint;

            if (sceIoWrite(g_fd, &entry, sizeof(GameEntry)) != (int)sizeof(GameEntry)) {
                io_err = 1;
                break;
            }
            h.num_entries++;

            if (map && idx < game_count) {
                snprintf(map[idx].game_id, sizeof(map[idx].game_id), "%s", entry.game_id);
                map[idx].uid = entry.uid;
                idx++;
            }
        }
    }

    /* Stage sessions.import.tmp */
    SceUID s_fd = -1;
    if (!io_err) {
        s_fd = sceIoOpen(sessions_tmp_path, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
        if (s_fd < 0) {
            s_fd = sceIoOpen(sessions_tmp_path, PSP_O_RDWR | PSP_O_CREAT, 0777);
        }
        if (s_fd < 0) {
            io_err = 1;
        }
    }

    if (!io_err && s_fd >= 0) {
        cJSON *s_item;
        cJSON_ArrayForEach(s_item, sessions_arr) {
            cJSON *j_id = cJSON_GetObjectItemCaseSensitive(s_item, "game_id");
            cJSON *j_dur = cJSON_GetObjectItemCaseSensitive(s_item, "duration");
            cJSON *j_ts = cJSON_GetObjectItemCaseSensitive(s_item, "timestamp");

            if (cJSON_IsString(j_id) && cJSON_IsNumber(j_dur) && cJSON_IsNumber(j_ts)) {
                u32 session_uid = 0;
                if (map) {
                    for (int k = 0; k < idx; k++) {
                        if (strcmp(map[k].game_id, j_id->valuestring) == 0) {
                            session_uid = map[k].uid;
                            break;
                        }
                    }
                }

                if (session_uid > 0) {
                    SessionEntry entry;
                    entry.game_uid = session_uid;
                    entry.duration = (u32)j_dur->valueint;
                    entry.timestamp = (u32)j_ts->valueint;
                    if (sceIoWrite(s_fd, &entry, sizeof(SessionEntry)) != (int)sizeof(SessionEntry)) {
                        io_err = 1;
                        break;
                    }
                }
            }
        }
        if (sceIoClose(s_fd) < 0) {
            io_err = 1;
        }
        s_fd = -1;
    }

    if (s_fd >= 0) sceIoClose(s_fd);

    u32 staged_sessions_crc = 0;
    if (!io_err) {
        if (db_tx_calc_file_crc(sessions_tmp_path, &staged_sessions_crc, NULL) != DB_TX_OK) {
            io_err = 1;
        }
    }

    if (!io_err) {
        /* Finalize games.import.tmp headers bound to target_gen and staged_sessions_crc */
        h.ready_flag = GAMEDIARY_MAGIC;
        h.reserved[0] = target_gen;
        h.reserved[1] = staged_sessions_crc;
        h.checksum = calculate_generic_checksum(&h, sizeof(GameRegistryHeader), offsetof(GameRegistryHeader, checksum));

        if (sceIoLseek(g_fd, 0, PSP_SEEK_SET) < 0 ||
            sceIoWrite(g_fd, &h, sizeof(GameRegistryHeader)) != (int)sizeof(GameRegistryHeader) ||
            sceIoLseek(g_fd, 0, PSP_SEEK_END) < 0 ||
            sceIoWrite(g_fd, &h, sizeof(GameRegistryHeader)) != (int)sizeof(GameRegistryHeader)) {
            io_err = 1;
        }
    }

    if (sceIoClose(g_fd) < 0) {
        io_err = 1;
    }

    if (map) free(map);
    cJSON_Delete(root);

    if (io_err) {
        db_tx_abort_staging(db_dir);
        return -7;
    }

    /* Validate structurally, commit (PREPARED -> COMMITTED), promote, purge journals,
     * bind generation manifests (B1..B5), and finalize (F1..F5). */
    int tx_res = db_tx_execute_staged_import(db_dir, journals_dir, &intent, NULL);
    return (tx_res == DB_TX_OK) ? 0 : -8;
}
