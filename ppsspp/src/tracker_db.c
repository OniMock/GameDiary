/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Per-Game Tracker Database Implementation
 *
 *  Compatible with GameDiary PSP tracker.dat Schema v1
 * -------------------------------------------------------------
 */

#include "tracker_db.h"
#include <pspkernel.h>
#include <pspiofilemgr.h>
#include <stddef.h>
#include <string.h>
#include <stdio.h>

#define TRACKER_IO_CHUNK     1024
#define TRACKER_IO_YIELD_US  1000

static char s_tracker_path[160] = TRACKER_DB_DEFAULT_PATH;
static u8 s_tracker_chunk[TRACKER_IO_CHUNK];

static void io_yield(void) {
    sceKernelDelayThread(TRACKER_IO_YIELD_US);
}

void tracker_db_set_path(const char *tracker_dat_path) {
    if (!tracker_dat_path || tracker_dat_path[0] == '\0') {
        strncpy(s_tracker_path, TRACKER_DB_DEFAULT_PATH, sizeof(s_tracker_path) - 1);
    } else {
        strncpy(s_tracker_path, tracker_dat_path, sizeof(s_tracker_path) - 1);
    }
    s_tracker_path[sizeof(s_tracker_path) - 1] = '\0';
}

const char *tracker_db_get_path(void) {
    return s_tracker_path;
}

static int path_is_set(void) {
    return s_tracker_path[0] != '\0';
}

static int game_id_valid(const char *game_id) {
    if (!game_id || game_id[0] == '\0') return 0;
    if (strlen(game_id) >= TRACKER_GAME_ID_LEN) return 0;
    return 1;
}

static int validate_header(const TrackerHeader *h) {
    if (!h) return 0;
    return (h->magic == TRACKER_MAGIC && h->version == TRACKER_DB_VERSION);
}

static int entry_matches_id(const TrackerEntry *e, const char *game_id) {
    if (!e || !game_id) return 0;
    return strncmp(e->game_id, game_id, TRACKER_GAME_ID_LEN) == 0;
}

static void ensure_parent_dir(void) {
    char dir[160];
    strncpy(dir, s_tracker_path, sizeof(dir) - 1);
    dir[sizeof(dir) - 1] = '\0';
    char *slash = strrchr(dir, '/');
    if (slash) {
        *slash = '\0';
        sceIoMkdir(dir, 0777);
    }
}

TrackerDbStatus tracker_db_query(const char *game_id) {
    if (!path_is_set() || !game_id_valid(game_id)) {
        return TRACKER_DB_ERR_INVALID_ARG;
    }

    SceUID fd = sceIoOpen(s_tracker_path, PSP_O_RDONLY, 0777);
    if (fd < 0) {
        return TRACKER_DB_ERR_NOT_FOUND;
    }

    TrackerHeader hdr;
    memset(&hdr, 0, sizeof(hdr));
    int n = sceIoRead(fd, &hdr, sizeof(hdr));
    if (n < 0) {
        sceIoClose(fd);
        return TRACKER_DB_ERR_IO;
    }
    if (n != (int)sizeof(TrackerHeader) || !validate_header(&hdr)) {
        sceIoClose(fd);
        return TRACKER_DB_ERR_CORRUPT;
    }

    SceOff sz = sceIoLseek(fd, 0, PSP_SEEK_END);
    if (sz < 0) {
        sceIoClose(fd);
        return TRACKER_DB_ERR_IO;
    }
    if (sz < (SceOff)sizeof(TrackerHeader)) {
        sceIoClose(fd);
        return TRACKER_DB_ERR_CORRUPT;
    }

    SceOff data_bytes = sz - (SceOff)sizeof(TrackerHeader);
    if ((data_bytes % (SceOff)sizeof(TrackerEntry)) != 0) {
        sceIoClose(fd);
        return TRACKER_DB_ERR_CORRUPT;
    }

    u32 actual_entries = (u32)(data_bytes / (SceOff)sizeof(TrackerEntry));
    if (actual_entries != hdr.entry_count) {
        sceIoClose(fd);
        return TRACKER_DB_ERR_CORRUPT;
    }

    if (hdr.entry_count == 0) {
        sceIoClose(fd);
        return TRACKER_DB_STATE_ACTIVE;
    }

    sceIoLseek(fd, (SceOff)sizeof(TrackerHeader), PSP_SEEK_SET);

    int found = 0;
    for (;;) {
        int rb = sceIoRead(fd, s_tracker_chunk, sizeof(s_tracker_chunk));
        if (rb < 0) {
            sceIoClose(fd);
            return TRACKER_DB_ERR_IO;
        }
        if (rb == 0) {
            break;
        }
        io_yield();

        u32 pos = 0;
        while (pos + sizeof(TrackerEntry) <= (u32)rb) {
            TrackerEntry *e = (TrackerEntry *)(s_tracker_chunk + pos);
            if (entry_matches_id(e, game_id)) {
                found = 1;
                break;
            }
            pos += sizeof(TrackerEntry);
        }
        if (found || rb < (int)sizeof(s_tracker_chunk)) {
            break;
        }
    }

    sceIoClose(fd);
    return found ? TRACKER_DB_STATE_BLOCKED : TRACKER_DB_STATE_ACTIVE;
}

static int write_fresh_with_entry(const char *game_id) {
    char tmp_path[180];
    snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", s_tracker_path);

    ensure_parent_dir();

    SceUID fd = sceIoOpen(tmp_path, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    if (fd < 0) {
        return TRACKER_DB_ERR_IO;
    }

    TrackerHeader hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.magic = TRACKER_MAGIC;
    hdr.version = TRACKER_DB_VERSION;
    hdr.entry_count = 1;

    if (sceIoWrite(fd, &hdr, sizeof(hdr)) != (int)sizeof(hdr)) {
        sceIoClose(fd);
        sceIoRemove(tmp_path);
        return TRACKER_DB_ERR_IO;
    }

    TrackerEntry ent;
    memset(&ent, 0, sizeof(ent));
    strncpy(ent.game_id, game_id, sizeof(ent.game_id) - 1);

    if (sceIoWrite(fd, &ent, sizeof(ent)) != (int)sizeof(ent)) {
        sceIoClose(fd);
        sceIoRemove(tmp_path);
        return TRACKER_DB_ERR_IO;
    }

    sceIoClose(fd);
    sceIoRemove(s_tracker_path);
    if (sceIoRename(tmp_path, s_tracker_path) < 0) {
        sceIoRemove(tmp_path);
        return TRACKER_DB_ERR_IO;
    }

    return 0;
}

static int append_entry_to_existing(const char *game_id) {
    SceUID fd = sceIoOpen(s_tracker_path, PSP_O_RDWR, 0777);
    if (fd < 0) {
        return TRACKER_DB_ERR_IO;
    }

    TrackerHeader hdr;
    int n = sceIoRead(fd, &hdr, sizeof(hdr));
    if (n < 0) {
        sceIoClose(fd);
        return TRACKER_DB_ERR_IO;
    }
    if (n != (int)sizeof(hdr) || !validate_header(&hdr)) {
        sceIoClose(fd);
        return TRACKER_DB_ERR_CORRUPT;
    }

    TrackerEntry ent;
    memset(&ent, 0, sizeof(ent));
    strncpy(ent.game_id, game_id, sizeof(ent.game_id) - 1);

    sceIoLseek(fd, 0, PSP_SEEK_END);
    if (sceIoWrite(fd, &ent, sizeof(ent)) != (int)sizeof(ent)) {
        sceIoClose(fd);
        return TRACKER_DB_ERR_IO;
    }

    hdr.entry_count++;
    sceIoLseek(fd, offsetof(TrackerHeader, entry_count), PSP_SEEK_SET);
    if (sceIoWrite(fd, &hdr.entry_count, sizeof(hdr.entry_count)) != (int)sizeof(hdr.entry_count)) {
        sceIoClose(fd);
        return TRACKER_DB_ERR_IO;
    }

    sceIoClose(fd);
    return 0;
}

static int rewrite_db_without_entry(const char *game_id) {
    char tmp_path[180];
    snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", s_tracker_path);

    SceUID in_fd = sceIoOpen(s_tracker_path, PSP_O_RDONLY, 0777);
    if (in_fd < 0) {
        return TRACKER_DB_ERR_IO;
    }

    TrackerHeader in_hdr;
    int in_n = sceIoRead(in_fd, &in_hdr, sizeof(in_hdr));
    if (in_n < 0) {
        sceIoClose(in_fd);
        return TRACKER_DB_ERR_IO;
    }
    if (in_n != (int)sizeof(in_hdr) || !validate_header(&in_hdr)) {
        sceIoClose(in_fd);
        return TRACKER_DB_ERR_CORRUPT;
    }

    SceUID out_fd = sceIoOpen(tmp_path, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    if (out_fd < 0) {
        sceIoClose(in_fd);
        return TRACKER_DB_ERR_IO;
    }

    TrackerHeader out_hdr;
    memset(&out_hdr, 0, sizeof(out_hdr));
    out_hdr.magic = TRACKER_MAGIC;
    out_hdr.version = TRACKER_DB_VERSION;
    out_hdr.entry_count = 0;

    if (sceIoWrite(out_fd, &out_hdr, sizeof(out_hdr)) != (int)sizeof(out_hdr)) {
        sceIoClose(in_fd);
        sceIoClose(out_fd);
        sceIoRemove(tmp_path);
        return TRACKER_DB_ERR_IO;
    }

    sceIoLseek(in_fd, (SceOff)sizeof(TrackerHeader), PSP_SEEK_SET);

    for (;;) {
        int n = sceIoRead(in_fd, s_tracker_chunk, sizeof(s_tracker_chunk));
        if (n < 0) {
            sceIoClose(in_fd);
            sceIoClose(out_fd);
            sceIoRemove(tmp_path);
            return TRACKER_DB_ERR_IO;
        }
        if (n == 0) {
            break;
        }
        io_yield();

        u32 pos = 0;
        while (pos + sizeof(TrackerEntry) <= (u32)n) {
            TrackerEntry *e = (TrackerEntry *)(s_tracker_chunk + pos);
            if (!entry_matches_id(e, game_id)) {
                if (sceIoWrite(out_fd, e, sizeof(TrackerEntry)) == (int)sizeof(TrackerEntry)) {
                    out_hdr.entry_count++;
                } else {
                    sceIoClose(in_fd);
                    sceIoClose(out_fd);
                    sceIoRemove(tmp_path);
                    return TRACKER_DB_ERR_IO;
                }
            }
            pos += sizeof(TrackerEntry);
        }

        if (n < (int)sizeof(s_tracker_chunk)) {
            break;
        }
    }

    sceIoClose(in_fd);

    /* Write updated entry_count in out_hdr */
    sceIoLseek(out_fd, offsetof(TrackerHeader, entry_count), PSP_SEEK_SET);
    if (sceIoWrite(out_fd, &out_hdr.entry_count, sizeof(out_hdr.entry_count)) != (int)sizeof(out_hdr.entry_count)) {
        sceIoClose(out_fd);
        sceIoRemove(tmp_path);
        return TRACKER_DB_ERR_IO;
    }
    sceIoClose(out_fd);

    sceIoRemove(s_tracker_path);
    if (sceIoRename(tmp_path, s_tracker_path) < 0) {
        sceIoRemove(tmp_path);
        return TRACKER_DB_ERR_IO;
    }

    return 0;
}

int tracker_db_add(const char *game_id) {
    if (!path_is_set() || !game_id_valid(game_id)) {
        return TRACKER_DB_ERR_INVALID_ARG;
    }

    TrackerDbStatus status = tracker_db_query(game_id);

    /* 1. Idempotent check: already blocked */
    if (status == TRACKER_DB_STATE_BLOCKED) {
        return 0;
    }

    /* 2. Error check: strictly abort without overwriting if file is corrupt or I/O failed */
    if (status == TRACKER_DB_ERR_IO || status == TRACKER_DB_ERR_CORRUPT) {
        return (int)status;
    }

    /* 3. File not found: fresh creation */
    if (status == TRACKER_DB_ERR_NOT_FOUND) {
        return write_fresh_with_entry(game_id);
    }

    /* 4. File valid and game absent: safe append */
    return append_entry_to_existing(game_id);
}

int tracker_db_remove(const char *game_id) {
    if (!path_is_set() || !game_id_valid(game_id)) {
        return TRACKER_DB_ERR_INVALID_ARG;
    }

    TrackerDbStatus status = tracker_db_query(game_id);

    /* 1. Idempotent check: already absent or file does not exist */
    if (status == TRACKER_DB_STATE_ACTIVE || status == TRACKER_DB_ERR_NOT_FOUND) {
        return 0;
    }

    /* 2. Error check: strictly abort without modifying if file is corrupt or I/O failed */
    if (status == TRACKER_DB_ERR_IO || status == TRACKER_DB_ERR_CORRUPT) {
        return (int)status;
    }

    /* 3. Game confirmed present: safe atomic rewrite excluding entry */
    return rewrite_db_without_entry(game_id);
}

int tracker_db_contains(const char *game_id) {
    return (tracker_db_query(game_id) == TRACKER_DB_STATE_BLOCKED) ? 1 : 0;
}
