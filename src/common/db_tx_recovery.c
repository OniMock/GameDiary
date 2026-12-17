/**
 * -------------------------------------------------------------
 *  GameDiary — Shared Transactional Import & Recovery Coordinator
 * -------------------------------------------------------------
 */

#include "common/db_tx_recovery.h"

#include <stdio.h>
#include <string.h>
#include <stddef.h>
#include <time.h>

#define DB_TX_BACKUP_MANIFEST_MAGIC        0x4241434BU /* "BACK" */
#define DB_TX_CONSOLIDATION_MANIFEST_MAGIC 0x434D414EU /* "CMAN" */
#define DB_TX_CONSOLIDATION_INTENT_MAGIC   0x494E5454U /* "INTT" */
#define DB_TX_MANIFEST_SIZE                64U

#define DB_TX_BITMAP_BYTES                 2048U
#define DB_TX_BITMAP_BITS                  (DB_TX_BITMAP_BYTES * 8U) /* 16384 UIDs per window */
#define DB_TX_GAME_CHUNK_ENTRIES           16U                       /* 16 * 96 = 1536 bytes */
#define DB_TX_SESS_CHUNK_ENTRIES           64U                       /* 64 * 12 = 768 bytes */

/* Static BSS bitmap (2 KB) for zero-malloc UID validation */
static u8 s_tx_uid_bitmap[DB_TX_BITMAP_BYTES];

/* -------------------------------------------------------------
 *  Little-Endian Helpers & IEEE 802.3 CRC32
 * ------------------------------------------------------------- */

static void tx_put_le16(u8 *out, u16 val) {
    out[0] = (u8)(val & 0xFFU);
    out[1] = (u8)((val >> 8) & 0xFFU);
}

static void tx_put_le32(u8 *out, u32 val) {
    out[0] = (u8)(val & 0xFFU);
    out[1] = (u8)((val >> 8) & 0xFFU);
    out[2] = (u8)((val >> 16) & 0xFFU);
    out[3] = (u8)((val >> 24) & 0xFFU);
}

static void tx_put_le64(u8 *out, u64 val) {
    tx_put_le32(&out[0], (u32)(val & 0xFFFFFFFFULL));
    tx_put_le32(&out[4], (u32)((val >> 32) & 0xFFFFFFFFULL));
}

static u16 tx_get_le16(const u8 *in) {
    return (u16)((u16)in[0] | ((u16)in[1] << 8));
}

static u32 tx_get_le32(const u8 *in) {
    return (u32)in[0] |
           ((u32)in[1] << 8) |
           ((u32)in[2] << 16) |
           ((u32)in[3] << 24);
}

static u64 tx_get_le64(const u8 *in) {
    u64 lo = (u64)tx_get_le32(&in[0]);
    u64 hi = (u64)tx_get_le32(&in[4]);
    return lo | (hi << 32);
}

u32 db_tx_crc32_le(u32 seed, const void *buf, size_t len) {
    const u8 *p = (const u8 *)buf;
    u32 crc = ~seed;
    for (size_t i = 0; i < len; ++i) {
        crc ^= (u32)p[i];
        for (int b = 0; b < 8; ++b) {
            if (crc & 1U) {
                crc = (crc >> 1) ^ 0xEDB88320U;
            } else {
                crc >>= 1;
            }
        }
    }
    return ~crc;
}

static u32 tx_fnv1a_checksum(const void *data, size_t len, size_t skip_offset) {
    const u8 *bytes = (const u8 *)data;
    u32 hash = 0x811C9DC5U;
    for (size_t i = 0; i < len; ++i) {
        if (i >= skip_offset && i < skip_offset + 4U) continue;
        hash ^= bytes[i];
        hash *= 0x01000193U;
    }
    return hash;
}

/* -------------------------------------------------------------
 *  ImportIntent Pack / Unpack (64 Bytes Exact)
 * ------------------------------------------------------------- */

void db_tx_import_intent_pack(const ImportIntent *src, u8 out[64]) {
    u32 calc_crc;
    memset(out, 0, 64);
    tx_put_le32(&out[0],  src->intent_magic);
    tx_put_le16(&out[4],  src->format_version);
    tx_put_le16(&out[6],  src->intent_size);
    tx_put_le32(&out[8],  src->tx_id);
    out[12] = src->transaction_state;
    out[13] = src->has_preimport_backup;
    out[14] = src->reserved_flags[0];
    out[15] = src->reserved_flags[1];
    tx_put_le32(&out[16], src->games_tmp_crc);
    tx_put_le32(&out[20], src->sessions_tmp_crc);
    tx_put_le32(&out[24], src->games_tmp_size);
    tx_put_le32(&out[28], src->sessions_tmp_size);
    tx_put_le32(&out[32], src->pre_games_crc);
    tx_put_le32(&out[36], src->pre_sessions_crc);
    tx_put_le32(&out[40], src->pre_games_size);
    tx_put_le32(&out[44], src->pre_sessions_size);
    tx_put_le64(&out[48], src->creation_timestamp);
    tx_put_le32(&out[56], src->target_gen_id);

    calc_crc = db_tx_crc32_le(0, out, 60);
    tx_put_le32(&out[60], calc_crc);
}

int db_tx_import_intent_unpack(const u8 in[64], ImportIntent *dst) {
    u32 stored_crc;
    u32 calc_crc;

    if (!in || !dst) return DB_TX_ERR_INVALID_ARG;

    stored_crc = tx_get_le32(&in[60]);
    calc_crc = db_tx_crc32_le(0, in, 60);
    if (stored_crc != calc_crc) {
        return DB_TX_ERR_CHECKSUM;
    }

    dst->intent_magic = tx_get_le32(&in[0]);
    if (dst->intent_magic != IMPORT_INTENT_MAGIC) {
        return DB_TX_ERR_CORRUPT;
    }

    dst->format_version = tx_get_le16(&in[4]);
    dst->intent_size    = tx_get_le16(&in[6]);
    if (dst->format_version != IMPORT_INTENT_VER || dst->intent_size != IMPORT_INTENT_SIZE) {
        return DB_TX_ERR_UNSUPPORTED_VER;
    }

    dst->tx_id                = tx_get_le32(&in[8]);
    dst->transaction_state    = in[12];
    dst->has_preimport_backup = in[13];
    dst->reserved_flags[0]    = in[14];
    dst->reserved_flags[1]    = in[15];
    dst->games_tmp_crc        = tx_get_le32(&in[16]);
    dst->sessions_tmp_crc     = tx_get_le32(&in[20]);
    dst->games_tmp_size       = tx_get_le32(&in[24]);
    dst->sessions_tmp_size    = tx_get_le32(&in[28]);
    dst->pre_games_crc        = tx_get_le32(&in[32]);
    dst->pre_sessions_crc     = tx_get_le32(&in[36]);
    dst->pre_games_size       = tx_get_le32(&in[40]);
    dst->pre_sessions_size    = tx_get_le32(&in[44]);
    dst->creation_timestamp   = tx_get_le64(&in[48]);
    dst->target_gen_id        = tx_get_le32(&in[56]);
    dst->checksum             = stored_crc;

    if (dst->tx_id == 0 || dst->target_gen_id == 0 ||
        (dst->transaction_state != DB_TX_STATE_PREPARED &&
         dst->transaction_state != DB_TX_STATE_COMMITTED) ||
        (dst->has_preimport_backup > 1U)) {
        return DB_TX_ERR_CORRUPT;
    }

    return DB_TX_OK;
}

/* -------------------------------------------------------------
 *  Low-Level Safe File I/O Helpers (PRO-C compatible, zero malloc)
 * ------------------------------------------------------------- */

static void tx_extract_device(const char *path, char *dev, size_t dev_sz) {
    const char *colon = path ? strchr(path, ':') : NULL;
    if (colon && (size_t)(colon - path + 1) < dev_sz) {
        size_t len = (size_t)(colon - path + 1);
        memcpy(dev, path, len);
        dev[len] = '\0';
    } else {
        snprintf(dev, dev_sz, "ms0:");
    }
}

static int tx_sync_dir(const char *dir_path) {
    char dev[16];
    tx_extract_device(dir_path, dev, sizeof(dev));
    return (sceIoSync(dev, 0) < 0) ? DB_TX_ERR_IO : DB_TX_OK;
}

static int tx_file_exists(const char *path) {
    SceUID fd = sceIoOpen(path, PSP_O_RDONLY, 0777);
    if (fd >= 0) {
        sceIoClose(fd);
        return 1;
    }
    return 0;
}

static int tx_safe_remove(const char *path) {
    if (!path || path[0] == '\0') return DB_TX_OK;
    if (!tx_file_exists(path)) return DB_TX_OK;
    return (sceIoRemove(path) < 0) ? DB_TX_ERR_IO : DB_TX_OK;
}

static SceUID tx_open_write_trunc(const char *path) {
    tx_safe_remove(path);
    SceUID fd = sceIoOpen(path, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    if (fd < 0) {
        fd = sceIoOpen(path, PSP_O_RDWR | PSP_O_CREAT, 0777);
    }
    return fd;
}

static int tx_write_exact_file(const char *path, const void *data, size_t len) {
    SceUID fd = tx_open_write_trunc(path);
    if (fd < 0) return DB_TX_ERR_IO;

    const u8 *p = (const u8 *)data;
    size_t remaining = len;
    while (remaining > 0) {
        int wr = sceIoWrite(fd, p, (SceSize)remaining);
        if (wr <= 0) {
            sceIoClose(fd);
            return DB_TX_ERR_IO;
        }
        p += (size_t)wr;
        remaining -= (size_t)wr;
    }

    if (sceIoClose(fd) < 0) {
        return DB_TX_ERR_IO;
    }
    return DB_TX_OK;
}

static int tx_copy_file(const char *src, const char *dst) {
    SceUID rfd = sceIoOpen(src, PSP_O_RDONLY, 0777);
    if (rfd < 0) return DB_TX_ERR_NOT_FOUND;

    SceOff src_sz = sceIoLseek(rfd, 0, PSP_SEEK_END);
    if (src_sz < 0) {
        sceIoClose(rfd);
        return DB_TX_ERR_IO;
    }
    if (sceIoLseek(rfd, 0, PSP_SEEK_SET) < 0) {
        sceIoClose(rfd);
        return DB_TX_ERR_IO;
    }

    SceUID wfd = tx_open_write_trunc(dst);
    if (wfd < 0) {
        sceIoClose(rfd);
        return DB_TX_ERR_IO;
    }

    u8 buf[512];
    SceOff copied = 0;
    while (copied < src_sz) {
        SceOff rem = src_sz - copied;
        SceSize to_read = (rem > (SceOff)sizeof(buf)) ? (SceSize)sizeof(buf) : (SceSize)rem;
        int rd = sceIoRead(rfd, buf, to_read);
        if (rd <= 0) {
            sceIoClose(rfd);
            sceIoClose(wfd);
            tx_safe_remove(dst);
            return DB_TX_ERR_IO;
        }
        int wr = sceIoWrite(wfd, buf, (SceSize)rd);
        if (wr != rd) {
            sceIoClose(rfd);
            sceIoClose(wfd);
            tx_safe_remove(dst);
            return DB_TX_ERR_IO;
        }
        copied += (SceOff)rd;
    }

    sceIoClose(rfd);
    if (sceIoClose(wfd) < 0) {
        tx_safe_remove(dst);
        return DB_TX_ERR_IO;
    }
    return DB_TX_OK;
}

static int tx_promote_file(const char *tmp_path, const char *dst_path) {
    if (tx_file_exists(dst_path)) {
        if (sceIoRemove(dst_path) < 0) {
            return DB_TX_ERR_IO;
        }
    }
    if (sceIoRename(tmp_path, dst_path) < 0) {
        return DB_TX_ERR_IO;
    }
    return DB_TX_OK;
}

int db_tx_calc_file_crc(const char *path, u32 *out_crc, u32 *out_size) {
    if (out_crc) *out_crc = 0;
    if (out_size) *out_size = 0;
    if (!path) return DB_TX_ERR_INVALID_ARG;

    SceUID fd = sceIoOpen(path, PSP_O_RDONLY, 0777);
    if (fd < 0) return DB_TX_ERR_NOT_FOUND;

    SceOff sz = sceIoLseek(fd, 0, PSP_SEEK_END);
    if (sz < 0) {
        sceIoClose(fd);
        return DB_TX_ERR_IO;
    }
    if (sz == 0) {
        sceIoClose(fd);
        return DB_TX_OK;
    }

    if (sceIoLseek(fd, 0, PSP_SEEK_SET) < 0) {
        sceIoClose(fd);
        return DB_TX_ERR_IO;
    }

    u8 chunk[512];
    u32 crc = 0;
    SceOff total_rd = 0;
    while (total_rd < sz) {
        SceOff rem = sz - total_rd;
        SceSize to_read = (rem > (SceOff)sizeof(chunk)) ? (SceSize)sizeof(chunk) : (SceSize)rem;
        int rd = sceIoRead(fd, chunk, to_read);
        if (rd <= 0) {
            sceIoClose(fd);
            return DB_TX_ERR_IO;
        }
        crc = db_tx_crc32_le(crc, chunk, (size_t)rd);
        total_rd += (SceOff)rd;
    }

    sceIoClose(fd);
    if (out_crc) *out_crc = crc;
    if (out_size) *out_size = (u32)sz;
    return DB_TX_OK;
}

/* Returns: 1 = exact match, 0 = missing or mismatch, <0 = I/O error */
static int tx_file_matches_crc(const char *path, u32 expected_crc, u32 expected_size) {
    u32 actual_crc = 0;
    u32 actual_size = 0;
    int res = db_tx_calc_file_crc(path, &actual_crc, &actual_size);
    if (res == DB_TX_ERR_NOT_FOUND) return 0;
    if (res != DB_TX_OK) return DB_TX_ERR_IO;
    return (actual_crc == expected_crc && actual_size == expected_size) ? 1 : 0;
}

/* -------------------------------------------------------------
 *  Manifest Pack / Unpack Helpers (Byte-for-Byte Compatible)
 * ------------------------------------------------------------- */

static int tx_read_manifest_gen(const char *path, u32 expected_magic, u32 *out_gen) {
    if (out_gen) *out_gen = 0;
    SceUID fd = sceIoOpen(path, PSP_O_RDONLY, 0777);
    if (fd < 0) return DB_TX_ERR_NOT_FOUND;

    u8 raw[64];
    int rd = sceIoRead(fd, raw, 64);
    sceIoClose(fd);
    if (rd != 64) return DB_TX_ERR_CORRUPT;

    u32 stored_crc = tx_get_le32(&raw[60]);
    if (stored_crc != db_tx_crc32_le(0, raw, 60)) return DB_TX_ERR_CHECKSUM;
    if (tx_get_le32(&raw[0]) != expected_magic) return DB_TX_ERR_CORRUPT;
    if (tx_get_le16(&raw[6]) != DB_TX_MANIFEST_SIZE) return DB_TX_ERR_UNSUPPORTED_VER;

    if (out_gen) *out_gen = tx_get_le32(&raw[8]);
    return DB_TX_OK;
}

static int tx_write_manifest_atomic(const char *db_dir,
                                    const char *filename,
                                    u32 magic,
                                    u32 gen_id,
                                    u32 games_crc,
                                    u32 sessions_crc,
                                    u32 games_size,
                                    u32 sessions_size) {
    char tmp_path[280];
    char final_path[280];
    snprintf(tmp_path, sizeof(tmp_path), "%s/%s.tmp", db_dir, filename);
    snprintf(final_path, sizeof(final_path), "%s/%s", db_dir, filename);

    u8 raw[64];
    memset(raw, 0, sizeof(raw));
    tx_put_le32(&raw[0],  magic);
    tx_put_le16(&raw[4],  1U);
    tx_put_le16(&raw[6],  DB_TX_MANIFEST_SIZE);
    tx_put_le32(&raw[8],  gen_id);
    tx_put_le32(&raw[12], games_crc);
    tx_put_le32(&raw[16], sessions_crc);
    tx_put_le32(&raw[20], games_size);
    tx_put_le32(&raw[24], sessions_size);
    tx_put_le64(&raw[28], (u64)time(NULL));
    tx_put_le32(&raw[60], db_tx_crc32_le(0, raw, 60));

    if (tx_write_exact_file(tmp_path, raw, 64) != DB_TX_OK) {
        tx_safe_remove(tmp_path);
        return DB_TX_ERR_IO;
    }
    if (tx_sync_dir(db_dir) != DB_TX_OK) {
        tx_safe_remove(tmp_path);
        return DB_TX_ERR_IO;
    }
    if (tx_promote_file(tmp_path, final_path) != DB_TX_OK) {
        return DB_TX_ERR_IO;
    }
    return tx_sync_dir(db_dir);
}

/* -------------------------------------------------------------
 *  Zero-Malloc Structural Validator (Sliding-Window Bitset)
 * ------------------------------------------------------------- */

static int tx_parse_gen_from_bak_name(const char *name, u32 *out_gen) {
    const char *p = NULL;
    if (strncmp(name, "games.gen_", 10) == 0) {
        p = name + 10;
    } else if (strncmp(name, "sessions.gen_", 13) == 0) {
        p = name + 13;
    } else {
        return 0;
    }

    if (*p < '0' || *p > '9') return 0;
    u64 val = 0;
    while (*p >= '0' && *p <= '9') {
        val = val * 10ULL + (u64)(*p - '0');
        if (val > 0xFFFFFFFFULL) return 0;
        p++;
    }
    if (strcmp(p, ".bak") != 0) return 0;
    if (out_gen) *out_gen = (u32)val;
    return 1;
}

int db_tx_allocate_target_gen(const char *db_dir, u32 *out_target_gen) {
    if (!db_dir || !out_target_gen) return DB_TX_ERR_INVALID_ARG;

    u32 max_gen = 0;
    u32 g = 0;
    char path[280];

    snprintf(path, sizeof(path), "%s/backup.manifest", db_dir);
    if (tx_read_manifest_gen(path, DB_TX_BACKUP_MANIFEST_MAGIC, &g) == DB_TX_OK && g > max_gen) {
        max_gen = g;
    }

    snprintf(path, sizeof(path), "%s/consolidation.manifest", db_dir);
    if (tx_read_manifest_gen(path, DB_TX_CONSOLIDATION_MANIFEST_MAGIC, &g) == DB_TX_OK && g > max_gen) {
        max_gen = g;
    }

    snprintf(path, sizeof(path), "%s/%s", db_dir, GAMES_DAT);
    SceUID gfd = sceIoOpen(path, PSP_O_RDONLY, 0777);
    if (gfd >= 0) {
        GameRegistryHeader hdr;
        int rd = sceIoRead(gfd, &hdr, sizeof(hdr));
        sceIoClose(gfd);
        if (rd == (int)sizeof(hdr) &&
            hdr.magic == GAMEDIARY_MAGIC &&
            hdr.version == DB_VERSION &&
            hdr.ready_flag == GAMEDIARY_MAGIC &&
            hdr.checksum == tx_fnv1a_checksum(&hdr, sizeof(hdr), offsetof(GameRegistryHeader, checksum))) {
            if (hdr.reserved[0] > max_gen) {
                max_gen = hdr.reserved[0];
            }
        }
    }

    SceUID dfd = sceIoDopen(db_dir);
    if (dfd >= 0) {
        SceIoDirent dent;
        memset(&dent, 0, sizeof(dent));
        while (sceIoDread(dfd, &dent) > 0) {
            u32 bgen = 0;
            if (tx_parse_gen_from_bak_name(dent.d_name, &bgen) && bgen > max_gen) {
                max_gen = bgen;
            }
            memset(&dent, 0, sizeof(dent));
        }
        sceIoDclose(dfd);
    }

    if (max_gen == 0xFFFFFFFFU) {
        return DB_TX_ERR_UNSUPPORTED_VER;
    }

    *out_target_gen = max_gen + 1U;
    return DB_TX_OK;
}

int db_tx_validate_database_pair(const char *games_path,
                                 const char *sessions_path,
                                 GameRegistryHeader *out_header,
                                 u32 *out_sess_crc,
                                 u32 *out_sess_count,
                                 char *reason_buf,
                                 size_t reason_size) {
    if (!games_path || !sessions_path || !out_header || !out_sess_crc) {
        return DB_TX_ERR_INVALID_ARG;
    }
    memset(out_header, 0, sizeof(GameRegistryHeader));
    *out_sess_crc = 0;
    if (out_sess_count) *out_sess_count = 0;

    SceUID gfd = sceIoOpen(games_path, PSP_O_RDONLY, 0777);
    if (gfd < 0) {
        if (reason_buf) snprintf(reason_buf, reason_size, "cannot open games.dat");
        return DB_TX_ERR_NOT_FOUND;
    }

    SceOff gsz = sceIoLseek(gfd, 0, PSP_SEEK_END);
    if (gsz < 0) {
        sceIoClose(gfd);
        if (reason_buf) snprintf(reason_buf, reason_size, "lseek failed on games.dat");
        return DB_TX_ERR_IO;
    }
    if (gsz < (SceOff)sizeof(GameRegistryHeader)) {
        sceIoClose(gfd);
        if (reason_buf) snprintf(reason_buf, reason_size, "games.dat smaller than header (sz=%lld)", (long long)gsz);
        return DB_TX_ERR_CORRUPT;
    }

    if (sceIoLseek(gfd, 0, PSP_SEEK_SET) < 0) {
        sceIoClose(gfd);
        if (reason_buf) snprintf(reason_buf, reason_size, "lseek start failed on games.dat");
        return DB_TX_ERR_IO;
    }

    GameRegistryHeader prim_hdr;
    if (sceIoRead(gfd, &prim_hdr, sizeof(prim_hdr)) != (int)sizeof(prim_hdr)) {
        sceIoClose(gfd);
        if (reason_buf) snprintf(reason_buf, reason_size, "failed to read primary header");
        return DB_TX_ERR_IO;
    }

    if (prim_hdr.magic != GAMEDIARY_MAGIC) {
        sceIoClose(gfd);
        if (reason_buf) snprintf(reason_buf, reason_size, "bad primary magic 0x%08X", (unsigned int)prim_hdr.magic);
        return DB_TX_ERR_CORRUPT;
    }
    if (prim_hdr.version != DB_VERSION) {
        sceIoClose(gfd);
        if (reason_buf) snprintf(reason_buf, reason_size, "unsupported version %u", (unsigned int)prim_hdr.version);
        return DB_TX_ERR_CORRUPT;
    }
    if (prim_hdr.ready_flag != GAMEDIARY_MAGIC) {
        sceIoClose(gfd);
        if (reason_buf) snprintf(reason_buf, reason_size, "incomplete write: ready_flag=0x%08X", (unsigned int)prim_hdr.ready_flag);
        return DB_TX_ERR_CORRUPT;
    }

    u32 expected_chk = tx_fnv1a_checksum(&prim_hdr, sizeof(prim_hdr), offsetof(GameRegistryHeader, checksum));
    if (prim_hdr.checksum != expected_chk) {
        sceIoClose(gfd);
        if (reason_buf) snprintf(reason_buf, reason_size, "checksum mismatch (0x%08X vs 0x%08X)",
                                 (unsigned int)prim_hdr.checksum, (unsigned int)expected_chk);
        return DB_TX_ERR_CORRUPT;
    }

    if (prim_hdr.num_entries == 0) {
        if (gsz != (SceOff)sizeof(GameRegistryHeader) &&
            gsz != (SceOff)(sizeof(GameRegistryHeader) * 2U)) {
            sceIoClose(gfd);
            if (reason_buf) snprintf(reason_buf, reason_size, "empty games.dat unexpected size %lld", (long long)gsz);
            return DB_TX_ERR_CORRUPT;
        }
    } else {
        if (prim_hdr.next_uid <= 1U) {
            sceIoClose(gfd);
            if (reason_buf) snprintf(reason_buf, reason_size, "invalid next_uid=%u for %u entries",
                                     (unsigned int)prim_hdr.next_uid, (unsigned int)prim_hdr.num_entries);
            return DB_TX_ERR_CORRUPT;
        }
        SceOff expected_sz = (SceOff)sizeof(GameRegistryHeader) +
                             (SceOff)prim_hdr.num_entries * (SceOff)sizeof(GameEntry) +
                             (SceOff)sizeof(GameRegistryHeader);
        if (gsz != expected_sz) {
            sceIoClose(gfd);
            if (reason_buf) snprintf(reason_buf, reason_size, "games.dat size %lld != expected %lld",
                                     (long long)gsz, (long long)expected_sz);
            return DB_TX_ERR_CORRUPT;
        }

        if (sceIoLseek(gfd, gsz - (SceOff)sizeof(GameRegistryHeader), PSP_SEEK_SET) < 0) {
            sceIoClose(gfd);
            if (reason_buf) snprintf(reason_buf, reason_size, "lseek trailing header failed");
            return DB_TX_ERR_IO;
        }
        GameRegistryHeader trail_hdr;
        if (sceIoRead(gfd, &trail_hdr, sizeof(trail_hdr)) != (int)sizeof(trail_hdr)) {
            sceIoClose(gfd);
            if (reason_buf) snprintf(reason_buf, reason_size, "failed to read trailing backup header");
            return DB_TX_ERR_IO;
        }
        if (trail_hdr.magic != prim_hdr.magic ||
            trail_hdr.version != prim_hdr.version ||
            trail_hdr.num_entries != prim_hdr.num_entries ||
            trail_hdr.next_uid != prim_hdr.next_uid ||
            trail_hdr.ready_flag != prim_hdr.ready_flag ||
            trail_hdr.checksum != prim_hdr.checksum) {
            sceIoClose(gfd);
            if (reason_buf) snprintf(reason_buf, reason_size, "trailing header mismatch with primary");
            return DB_TX_ERR_CORRUPT;
        }
    }

    /* Open sessions.dat once if present */
    SceUID sfd = sceIoOpen(sessions_path, PSP_O_RDONLY, 0777);
    SceOff ssz = 0;
    u32 sess_count = 0;
    if (sfd >= 0) {
        ssz = sceIoLseek(sfd, 0, PSP_SEEK_END);
        if (ssz < 0) {
            sceIoClose(sfd);
            sceIoClose(gfd);
            if (reason_buf) snprintf(reason_buf, reason_size, "lseek failed on sessions.dat");
            return DB_TX_ERR_IO;
        }
        if (ssz > 0) {
            if ((ssz % (SceOff)sizeof(SessionEntry)) != 0) {
                sceIoClose(sfd);
                sceIoClose(gfd);
                if (reason_buf) snprintf(reason_buf, reason_size, "sessions.dat size %lld not multiple of %u",
                                         (long long)ssz, (unsigned int)sizeof(SessionEntry));
                return DB_TX_ERR_CORRUPT;
            }
            sess_count = (u32)(ssz / (SceOff)sizeof(SessionEntry));
            if (prim_hdr.num_entries == 0) {
                sceIoClose(sfd);
                sceIoClose(gfd);
                if (reason_buf) snprintf(reason_buf, reason_size, "orphan sessions present in empty games.dat");
                return DB_TX_ERR_CORRUPT;
            }
        }
    }

    /* Sliding-window zero-malloc validation with sparse jump */
    GameEntry g_chunk[DB_TX_GAME_CHUNK_ENTRIES];
    SessionEntry s_chunk[DB_TX_SESS_CHUNK_ENTRIES];
    u32 sess_crc = 0;
    u32 window_base = 0;
    u32 max_uid_seen = 0;
    int first_pass = 1;

    for (;;) {
        memset(s_tx_uid_bitmap, 0, sizeof(s_tx_uid_bitmap));
        u32 window_end = (window_base <= 0xFFFFFFFFU - DB_TX_BITMAP_BITS)
                         ? (window_base + DB_TX_BITMAP_BITS)
                         : 0xFFFFFFFFU;
        u32 next_min_uid = 0xFFFFFFFFU;
        int has_above_window = 0;

        /* Pass over games.dat */
        if (prim_hdr.num_entries > 0) {
            if (sceIoLseek(gfd, (SceOff)sizeof(GameRegistryHeader), PSP_SEEK_SET) < 0) {
                if (sfd >= 0) sceIoClose(sfd);
                sceIoClose(gfd);
                if (reason_buf) snprintf(reason_buf, reason_size, "lseek games entries failed");
                return DB_TX_ERR_IO;
            }

            u32 remaining = prim_hdr.num_entries;
            u32 idx = 0;
            while (remaining > 0) {
                u32 batch = (remaining > DB_TX_GAME_CHUNK_ENTRIES) ? DB_TX_GAME_CHUNK_ENTRIES : remaining;
                SceSize want = (SceSize)(batch * sizeof(GameEntry));
                if (sceIoRead(gfd, g_chunk, want) != (int)want) {
                    if (sfd >= 0) sceIoClose(sfd);
                    sceIoClose(gfd);
                    if (reason_buf) snprintf(reason_buf, reason_size, "failed reading game entry %u", (unsigned int)idx);
                    return DB_TX_ERR_IO;
                }

                for (u32 k = 0; k < batch; ++k, ++idx) {
                    u32 uid = g_chunk[k].uid;
                    if (first_pass) {
                        if (uid == 0 || uid >= prim_hdr.next_uid) {
                            if (sfd >= 0) sceIoClose(sfd);
                            sceIoClose(gfd);
                            if (reason_buf) snprintf(reason_buf, reason_size, "entry %u invalid uid=%u (next_uid=%u)",
                                                     (unsigned int)idx, (unsigned int)uid, (unsigned int)prim_hdr.next_uid);
                            return DB_TX_ERR_CORRUPT;
                        }
                        if (g_chunk[k].game_id[0] == '\0') {
                            if (sfd >= 0) sceIoClose(sfd);
                            sceIoClose(gfd);
                            if (reason_buf) snprintf(reason_buf, reason_size, "entry %u empty game_id", (unsigned int)idx);
                            return DB_TX_ERR_CORRUPT;
                        }
                        if (uid > max_uid_seen) max_uid_seen = uid;
                    }

                    if (uid >= window_base && uid < window_end) {
                        u32 bit = uid - window_base;
                        u32 byte_idx = bit >> 3;
                        u8 mask = (u8)(1U << (bit & 7U));
                        if (s_tx_uid_bitmap[byte_idx] & mask) {
                            if (sfd >= 0) sceIoClose(sfd);
                            sceIoClose(gfd);
                            if (reason_buf) snprintf(reason_buf, reason_size, "duplicate game uid=%u at index %u",
                                                     (unsigned int)uid, (unsigned int)idx);
                            return DB_TX_ERR_CORRUPT;
                        }
                        s_tx_uid_bitmap[byte_idx] |= mask;
                    } else if (uid >= window_end) {
                        has_above_window = 1;
                        if (uid < next_min_uid) next_min_uid = uid;
                    }
                }
                remaining -= batch;
            }
        }

        /* Pass over sessions.dat */
        if (sfd >= 0 && sess_count > 0) {
            if (sceIoLseek(sfd, 0, PSP_SEEK_SET) < 0) {
                sceIoClose(sfd);
                sceIoClose(gfd);
                if (reason_buf) snprintf(reason_buf, reason_size, "lseek sessions start failed");
                return DB_TX_ERR_IO;
            }

            u32 remaining = sess_count;
            u32 s_idx = 0;
            while (remaining > 0) {
                u32 batch = (remaining > DB_TX_SESS_CHUNK_ENTRIES) ? DB_TX_SESS_CHUNK_ENTRIES : remaining;
                SceSize want = (SceSize)(batch * sizeof(SessionEntry));
                if (sceIoRead(sfd, s_chunk, want) != (int)want) {
                    sceIoClose(sfd);
                    sceIoClose(gfd);
                    if (reason_buf) snprintf(reason_buf, reason_size, "failed reading sessions.dat");
                    return DB_TX_ERR_IO;
                }

                if (first_pass) {
                    sess_crc = db_tx_crc32_le(sess_crc, s_chunk, (size_t)want);
                }

                for (u32 k = 0; k < batch; ++k, ++s_idx) {
                    u32 suid = s_chunk[k].game_uid;
                    if (first_pass) {
                        if (s_chunk[k].duration >= 1000000000U) {
                            sceIoClose(sfd);
                            sceIoClose(gfd);
                            if (reason_buf) snprintf(reason_buf, reason_size, "session %u duration sanity failed (%u)",
                                                     (unsigned int)s_idx, (unsigned int)s_chunk[k].duration);
                            return DB_TX_ERR_CORRUPT;
                        }
                        if (suid == 0 || suid > max_uid_seen) {
                            sceIoClose(sfd);
                            sceIoClose(gfd);
                            if (reason_buf) snprintf(reason_buf, reason_size, "orphan session %u references non-existent game_uid %u",
                                                     (unsigned int)s_idx, (unsigned int)suid);
                            return DB_TX_ERR_CORRUPT;
                        }
                    }

                    if (suid >= window_base && suid < window_end) {
                        u32 bit = suid - window_base;
                        if ((s_tx_uid_bitmap[bit >> 3] & (u8)(1U << (bit & 7U))) == 0) {
                            sceIoClose(sfd);
                            sceIoClose(gfd);
                            if (reason_buf) snprintf(reason_buf, reason_size, "orphan session %u references non-existent game_uid %u",
                                                     (unsigned int)s_idx, (unsigned int)suid);
                            return DB_TX_ERR_CORRUPT;
                        }
                    } else if (suid >= window_end && !has_above_window) {
                        sceIoClose(sfd);
                        sceIoClose(gfd);
                        if (reason_buf) snprintf(reason_buf, reason_size, "orphan session %u references non-existent game_uid %u",
                                                 (unsigned int)s_idx, (unsigned int)suid);
                        return DB_TX_ERR_CORRUPT;
                    }
                }
                remaining -= batch;
            }
        }

        first_pass = 0;
        if (!has_above_window || window_end == 0xFFFFFFFFU) {
            break;
        }
        /* Direct jump to next occupied window */
        window_base = (next_min_uid / DB_TX_BITMAP_BITS) * DB_TX_BITMAP_BITS;
    }

    if (sfd >= 0) sceIoClose(sfd);
    sceIoClose(gfd);

    *out_header = prim_hdr;
    *out_sess_crc = sess_crc;
    if (out_sess_count) *out_sess_count = sess_count;
    return DB_TX_OK;
}

/* -------------------------------------------------------------
 *  Journal Purge & BINDING_GENERATION (B1..B5) & FINALIZING (F1..F5)
 * ------------------------------------------------------------- */

static int tx_purge_preimport_journals_and_intents(const char *db_dir, const char *journals_dir) {
    char path[512];

    if (journals_dir && journals_dir[0] != '\0') {
        size_t jdir_len = strlen(journals_dir);
        /* Loop until no jrn_*.dat remains (handles filesystems where unlink affects dopen iteration) */
        for (int pass = 0; pass < 64; ++pass) {
            SceUID dfd = sceIoDopen(journals_dir);
            if (dfd < 0) break;

            int removed_any = 0;
            char to_remove[8][64];
            int count = 0;

            SceIoDirent dent;
            memset(&dent, 0, sizeof(dent));
            while (count < 8 && sceIoDread(dfd, &dent) > 0) {
                if (strncmp(dent.d_name, "jrn_", 4) == 0) {
                    size_t nlen = strlen(dent.d_name);
                    if (nlen > 4U && nlen < sizeof(to_remove[0]) &&
                        jdir_len + 1U + nlen < sizeof(path)) {
                        memcpy(to_remove[count], dent.d_name, nlen + 1U);
                        count++;
                    }
                }
                memset(&dent, 0, sizeof(dent));
            }
            sceIoDclose(dfd);

            if (count == 0) break;
            for (int i = 0; i < count; ++i) {
                size_t nlen = strlen(to_remove[i]);
                if (jdir_len + 1U + nlen >= sizeof(path)) return DB_TX_ERR_IO;
                memcpy(path, journals_dir, jdir_len);
                path[jdir_len] = '/';
                memcpy(path + jdir_len + 1U, to_remove[i], nlen + 1U);
                if (sceIoRemove(path) < 0) {
                    return DB_TX_ERR_IO;
                }
                removed_any = 1;
            }
            if (!removed_any) break;
        }
    }

    int n = snprintf(path, sizeof(path), "%s/consolidation.intent", db_dir);
    if (n < 0 || (size_t)n >= sizeof(path)) return DB_TX_ERR_IO;
    if (tx_safe_remove(path) != DB_TX_OK) return DB_TX_ERR_IO;
    n = snprintf(path, sizeof(path), "%s/restore.intent", db_dir);
    if (n < 0 || (size_t)n >= sizeof(path)) return DB_TX_ERR_IO;
    if (tx_safe_remove(path) != DB_TX_OK) return DB_TX_ERR_IO;

    return tx_sync_dir(db_dir);
}

static int tx_binding_generation(const char *db_dir, const ImportIntent *commit) {
    char games_path[280], sessions_path[280];
    char gbak_tmp[280], sbak_tmp[280];
    char gbak_final[280], sbak_final[280];

    snprintf(games_path, sizeof(games_path), "%s/%s", db_dir, GAMES_DAT);
    snprintf(sessions_path, sizeof(sessions_path), "%s/%s", db_dir, SESSIONS_DAT);
    snprintf(gbak_tmp, sizeof(gbak_tmp), "%s/games.gen_%u.bak.tmp", db_dir, (unsigned int)commit->target_gen_id);
    snprintf(sbak_tmp, sizeof(sbak_tmp), "%s/sessions.gen_%u.bak.tmp", db_dir, (unsigned int)commit->target_gen_id);
    snprintf(gbak_final, sizeof(gbak_final), "%s/games.gen_%u.bak", db_dir, (unsigned int)commit->target_gen_id);
    snprintf(sbak_final, sizeof(sbak_final), "%s/sessions.gen_%u.bak", db_dir, (unsigned int)commit->target_gen_id);

    /* B1 & B2: Create and verify generation backups if not already matching */
    int gbak_ok = tx_file_matches_crc(gbak_final, commit->games_tmp_crc, commit->games_tmp_size);
    if (gbak_ok < 0) return DB_TX_ERR_IO;
    if (!gbak_ok) {
        if (tx_copy_file(games_path, gbak_tmp) != DB_TX_OK) return DB_TX_ERR_IO;
        if (tx_sync_dir(db_dir) != DB_TX_OK) return DB_TX_ERR_IO;
        if (tx_file_matches_crc(gbak_tmp, commit->games_tmp_crc, commit->games_tmp_size) != 1) {
            tx_safe_remove(gbak_tmp);
            return DB_TX_ERR_IO;
        }
        if (tx_promote_file(gbak_tmp, gbak_final) != DB_TX_OK) return DB_TX_ERR_IO;
        if (tx_sync_dir(db_dir) != DB_TX_OK) return DB_TX_ERR_IO;
    }

    int sbak_ok = tx_file_matches_crc(sbak_final, commit->sessions_tmp_crc, commit->sessions_tmp_size);
    if (sbak_ok < 0) return DB_TX_ERR_IO;
    if (!sbak_ok) {
        if (tx_copy_file(sessions_path, sbak_tmp) != DB_TX_OK) return DB_TX_ERR_IO;
        if (tx_sync_dir(db_dir) != DB_TX_OK) return DB_TX_ERR_IO;
        if (tx_file_matches_crc(sbak_tmp, commit->sessions_tmp_crc, commit->sessions_tmp_size) != 1) {
            tx_safe_remove(sbak_tmp);
            return DB_TX_ERR_IO;
        }
        if (tx_promote_file(sbak_tmp, sbak_final) != DB_TX_OK) return DB_TX_ERR_IO;
        if (tx_sync_dir(db_dir) != DB_TX_OK) return DB_TX_ERR_IO;
    }

    /* B_GATE: Confirm both generation backups match new CRCs before touching manifests */
    if (tx_file_matches_crc(gbak_final, commit->games_tmp_crc, commit->games_tmp_size) != 1 ||
        tx_file_matches_crc(sbak_final, commit->sessions_tmp_crc, commit->sessions_tmp_size) != 1) {
        return DB_TX_ERR_IO;
    }

    /* B3: Write backup.manifest for target_gen_id */
    if (tx_write_manifest_atomic(db_dir, "backup.manifest", DB_TX_BACKUP_MANIFEST_MAGIC,
                                 commit->target_gen_id, commit->games_tmp_crc, commit->sessions_tmp_crc,
                                 commit->games_tmp_size, commit->sessions_tmp_size) != DB_TX_OK) {
        return DB_TX_ERR_IO;
    }

    /* B4: Write consolidation.manifest for target_gen_id */
    if (tx_write_manifest_atomic(db_dir, "consolidation.manifest", DB_TX_CONSOLIDATION_MANIFEST_MAGIC,
                                 commit->target_gen_id, commit->games_tmp_crc, commit->sessions_tmp_crc,
                                 commit->games_tmp_size, commit->sessions_tmp_size) != DB_TX_OK) {
        return DB_TX_ERR_IO;
    }

    /* B5: Best-effort cleanup of older generation backups (k != target_gen_id) */
    size_t db_len = strlen(db_dir);
    for (int pass = 0; pass < 32; ++pass) {
        SceUID dfd = sceIoDopen(db_dir);
        if (dfd < 0) break;

        char old_baks[8][64];
        int count = 0;
        SceIoDirent dent;
        memset(&dent, 0, sizeof(dent));
        while (count < 8 && sceIoDread(dfd, &dent) > 0) {
            u32 bgen = 0;
            if (tx_parse_gen_from_bak_name(dent.d_name, &bgen) && bgen != commit->target_gen_id) {
                size_t nlen = strlen(dent.d_name);
                if (nlen < sizeof(old_baks[0]) && db_len + 1U + nlen < 512U) {
                    memcpy(old_baks[count], dent.d_name, nlen + 1U);
                    count++;
                }
            }
            memset(&dent, 0, sizeof(dent));
        }
        sceIoDclose(dfd);

        if (count == 0) break;
        for (int i = 0; i < count; ++i) {
            char old_path[512];
            size_t nlen = strlen(old_baks[i]);
            if (db_len + 1U + nlen < sizeof(old_path)) {
                memcpy(old_path, db_dir, db_len);
                old_path[db_len] = '/';
                memcpy(old_path + db_len + 1U, old_baks[i], nlen + 1U);
                tx_safe_remove(old_path);
            }
        }
    }
    tx_sync_dir(db_dir);
    return DB_TX_OK;
}

/* Definitive Finalization Order: F1 (tmp and restoring) -> F2 (games.pre.bak) ->
 * F3 (sessions.pre.bak) -> F4 (import.intent) -> F5 (import.commit) */
static int tx_finalize_cleanup(const char *db_dir) {
    char p[280];

    /* F1 */
    snprintf(p, sizeof(p), "%s/%s", db_dir, GAMES_IMPORT_TMP);
    if (tx_safe_remove(p) != DB_TX_OK) return DB_TX_ERR_IO;
    snprintf(p, sizeof(p), "%s/%s", db_dir, SESSIONS_IMPORT_TMP);
    if (tx_safe_remove(p) != DB_TX_OK) return DB_TX_ERR_IO;
    snprintf(p, sizeof(p), "%s/games.restoring", db_dir);
    if (tx_safe_remove(p) != DB_TX_OK) return DB_TX_ERR_IO;
    snprintf(p, sizeof(p), "%s/sessions.restoring", db_dir);
    if (tx_safe_remove(p) != DB_TX_OK) return DB_TX_ERR_IO;
    tx_sync_dir(db_dir);

    /* F2 */
    snprintf(p, sizeof(p), "%s/%s", db_dir, GAMES_PREIMPORT_BAK);
    if (tx_safe_remove(p) != DB_TX_OK) return DB_TX_ERR_IO;
    tx_sync_dir(db_dir);

    /* F3 */
    snprintf(p, sizeof(p), "%s/%s", db_dir, SESSIONS_PREIMPORT_BAK);
    if (tx_safe_remove(p) != DB_TX_OK) return DB_TX_ERR_IO;
    tx_sync_dir(db_dir);

    /* F4: ALWAYS remove import.intent BEFORE import.commit */
    snprintf(p, sizeof(p), "%s/%s", db_dir, IMPORT_INTENT_FILE);
    if (tx_safe_remove(p) != DB_TX_OK) return DB_TX_ERR_IO;
    tx_sync_dir(db_dir);

    /* F5: Remove import.commit LAST */
    snprintf(p, sizeof(p), "%s/%s", db_dir, IMPORT_COMMIT_FILE);
    if (tx_safe_remove(p) != DB_TX_OK) return DB_TX_ERR_IO;
    return tx_sync_dir(db_dir);
}

/* -------------------------------------------------------------
 *  Read Intent File Helper
 * ------------------------------------------------------------- */

typedef enum {
    INTENT_FILE_ABSENT  = 0,
    INTENT_FILE_VALID   = 1,
    INTENT_FILE_CORRUPT = 2,
    INTENT_FILE_IO_ERR  = 3
} IntentFileState;

static IntentFileState tx_read_import_intent_file(const char *path, u8 expected_state, ImportIntent *out) {
    SceUID fd = sceIoOpen(path, PSP_O_RDONLY, 0777);
    if (fd < 0) return INTENT_FILE_ABSENT;

    SceOff sz = sceIoLseek(fd, 0, PSP_SEEK_END);
    if (sz < 0) {
        sceIoClose(fd);
        return INTENT_FILE_IO_ERR;
    }
    if (sz != (SceOff)IMPORT_INTENT_SIZE) {
        sceIoClose(fd);
        return INTENT_FILE_CORRUPT;
    }
    if (sceIoLseek(fd, 0, PSP_SEEK_SET) < 0) {
        sceIoClose(fd);
        return INTENT_FILE_IO_ERR;
    }

    u8 raw[64];
    int rd = sceIoRead(fd, raw, 64);
    sceIoClose(fd);
    if (rd != 64) {
        return (rd < 0) ? INTENT_FILE_IO_ERR : INTENT_FILE_CORRUPT;
    }

    if (db_tx_import_intent_unpack(raw, out) != DB_TX_OK) {
        return INTENT_FILE_CORRUPT;
    }
    if (out->transaction_state != expected_state) {
        return INTENT_FILE_CORRUPT;
    }
    return INTENT_FILE_VALID;
}

/* -------------------------------------------------------------
 *  Deterministic Import Recovery (PROMOTING, PAIR_GATE, ROLLBACK_PRE,
 *  OLD_PAIR_GATE, BINDING_GENERATION, FINALIZING F1..F5, SAFE_DORMANT)
 * ------------------------------------------------------------- */

static int tx_complete_committed_import(const char *db_dir,
                                        const char *journals_dir,
                                        const ImportIntent *commit,
                                        DbTxRecoveryInfo *out_info) {
    char games_path[280], sessions_path[280];
    char g_tmp[280], s_tmp[280];
    char g_pre[280], s_pre[280];
    char g_rest[280], s_rest[280];

    snprintf(games_path, sizeof(games_path), "%s/%s", db_dir, GAMES_DAT);
    snprintf(sessions_path, sizeof(sessions_path), "%s/%s", db_dir, SESSIONS_DAT);
    snprintf(g_tmp, sizeof(g_tmp), "%s/%s", db_dir, GAMES_IMPORT_TMP);
    snprintf(s_tmp, sizeof(s_tmp), "%s/%s", db_dir, SESSIONS_IMPORT_TMP);
    snprintf(g_pre, sizeof(g_pre), "%s/%s", db_dir, GAMES_PREIMPORT_BAK);
    snprintf(s_pre, sizeof(s_pre), "%s/%s", db_dir, SESSIONS_PREIMPORT_BAK);
    snprintf(g_rest, sizeof(g_rest), "%s/games.restoring", db_dir);
    snprintf(s_rest, sizeof(s_rest), "%s/sessions.restoring", db_dir);

    /* Step 1: Read-only pair availability assessment */
    int g_dat_new = tx_file_matches_crc(games_path, commit->games_tmp_crc, commit->games_tmp_size);
    int g_tmp_new = tx_file_matches_crc(g_tmp, commit->games_tmp_crc, commit->games_tmp_size);
    int s_dat_new = tx_file_matches_crc(sessions_path, commit->sessions_tmp_crc, commit->sessions_tmp_size);
    int s_tmp_new = tx_file_matches_crc(s_tmp, commit->sessions_tmp_crc, commit->sessions_tmp_size);
    if (g_dat_new < 0 || g_tmp_new < 0 || s_dat_new < 0 || s_tmp_new < 0) {
        return DB_TX_ERR_IO;
    }

    int new_pair_ready = ((g_dat_new || g_tmp_new) && (s_dat_new || s_tmp_new));

    if (new_pair_ready) {
        /* Branch 1: Roll-forward NEW pair */
        if (!g_dat_new) {
            if (tx_promote_file(g_tmp, games_path) != DB_TX_OK) return DB_TX_ERR_IO;
        }
        if (!s_dat_new) {
            if (tx_promote_file(s_tmp, sessions_path) != DB_TX_OK) return DB_TX_ERR_IO;
        }
        if (tx_sync_dir(db_dir) != DB_TX_OK) return DB_TX_ERR_IO;

        /* PAIR_GATE: Hard precondition before PURGING_JOURNALS and BINDING_GENERATION */
        if (tx_file_matches_crc(games_path, commit->games_tmp_crc, commit->games_tmp_size) != 1 ||
            tx_file_matches_crc(sessions_path, commit->sessions_tmp_crc, commit->sessions_tmp_size) != 1) {
            return DB_TX_ERR_CORRUPT;
        }

        if (tx_purge_preimport_journals_and_intents(db_dir, journals_dir) != DB_TX_OK) {
            return DB_TX_ERR_IO;
        }

        if (tx_binding_generation(db_dir, commit) != DB_TX_OK) {
            return DB_TX_ERR_IO;
        }

        if (tx_finalize_cleanup(db_dir) != DB_TX_OK) {
            return DB_TX_ERR_IO;
        }

        if (out_info) {
            out_info->generation_id = commit->target_gen_id;
            SceUID gfd = sceIoOpen(games_path, PSP_O_RDONLY, 0777);
            if (gfd >= 0) {
                GameRegistryHeader hdr;
                if (sceIoRead(gfd, &hdr, sizeof(hdr)) == (int)sizeof(hdr)) {
                    out_info->games_count = hdr.num_entries;
                }
                sceIoClose(gfd);
            }
            out_info->sessions_count = commit->sessions_tmp_size / (u32)sizeof(SessionEntry);
            snprintf(out_info->details, sizeof(out_info->details),
                     "Import committed and bound to Gen %u", (unsigned int)commit->target_gen_id);
        }
        return DB_TX_ROLLED_FORWARD;
    }

    /* Branch 2: NEW pair unavailable -> check verified OLD pair (including already-restored .dat!) */
    if (commit->has_preimport_backup == 1U) {
        int g_dat_old  = tx_file_matches_crc(games_path, commit->pre_games_crc, commit->pre_games_size);
        int g_bak_old  = tx_file_matches_crc(g_pre, commit->pre_games_crc, commit->pre_games_size);
        int g_rest_old = tx_file_matches_crc(g_rest, commit->pre_games_crc, commit->pre_games_size);
        int s_dat_old  = tx_file_matches_crc(sessions_path, commit->pre_sessions_crc, commit->pre_sessions_size);
        int s_bak_old  = tx_file_matches_crc(s_pre, commit->pre_sessions_crc, commit->pre_sessions_size);
        int s_rest_old = tx_file_matches_crc(s_rest, commit->pre_sessions_crc, commit->pre_sessions_size);
        if (g_dat_old < 0 || g_bak_old < 0 || g_rest_old < 0 ||
            s_dat_old < 0 || s_bak_old < 0 || s_rest_old < 0) {
            return DB_TX_ERR_IO;
        }

        int old_pair_ready = ((g_dat_old || g_bak_old || g_rest_old) &&
                              (s_dat_old || s_bak_old || s_rest_old));
        if (old_pair_ready) {
            /* Restore only missing/non-matching .dat file(s); NEVER delete *.preimport.bak before OLD_PAIR_GATE */
            if (!g_dat_old) {
                if (!g_rest_old) {
                    if (tx_copy_file(g_pre, g_rest) != DB_TX_OK) return DB_TX_ERR_IO;
                    if (tx_sync_dir(db_dir) != DB_TX_OK) return DB_TX_ERR_IO;
                    if (tx_file_matches_crc(g_rest, commit->pre_games_crc, commit->pre_games_size) != 1) {
                        return DB_TX_ERR_IO;
                    }
                }
                if (tx_promote_file(g_rest, games_path) != DB_TX_OK) return DB_TX_ERR_IO;
            }
            if (!s_dat_old) {
                if (!s_rest_old) {
                    if (tx_copy_file(s_pre, s_rest) != DB_TX_OK) return DB_TX_ERR_IO;
                    if (tx_sync_dir(db_dir) != DB_TX_OK) return DB_TX_ERR_IO;
                    if (tx_file_matches_crc(s_rest, commit->pre_sessions_crc, commit->pre_sessions_size) != 1) {
                        return DB_TX_ERR_IO;
                    }
                }
                if (tx_promote_file(s_rest, sessions_path) != DB_TX_OK) return DB_TX_ERR_IO;
            }
            if (tx_sync_dir(db_dir) != DB_TX_OK) return DB_TX_ERR_IO;

            /* OLD_PAIR_GATE: Verify BOTH .dat files match pre-import CRCs before cleanup */
            if (tx_file_matches_crc(games_path, commit->pre_games_crc, commit->pre_games_size) != 1 ||
                tx_file_matches_crc(sessions_path, commit->pre_sessions_crc, commit->pre_sessions_size) != 1) {
                return DB_TX_ERR_CORRUPT;
            }

            /* Do NOT purge journals or modify backup.manifest (they belong to the restored old DB) */
            if (tx_finalize_cleanup(db_dir) != DB_TX_OK) {
                return DB_TX_ERR_IO;
            }

            if (out_info) {
                snprintf(out_info->details, sizeof(out_info->details),
                         "Rolled back interrupted import to verified pre-import DB");
            }
            return DB_TX_ROLLED_BACK_OLD;
        }
    }

    /* Branch 3: Neither NEW nor OLD complete pair can be proven -> SAFE_DORMANT (zero deletion!) */
    if (out_info) {
        snprintf(out_info->details, sizeof(out_info->details),
                 "Ambiguous committed import: neither new nor pre-import pair complete");
    }
    return DB_TX_ERR_AMBIGUOUS;
}

int db_tx_recover_import(const char *db_dir,
                         const char *journals_dir,
                         DbTxRecoveryInfo *out_info) {
    if (!db_dir || db_dir[0] == '\0') return DB_TX_ERR_INVALID_ARG;
    if (out_info) memset(out_info, 0, sizeof(*out_info));

    char intent_path[280], commit_path[280];
    char games_path[280], sessions_path[280];
    snprintf(intent_path, sizeof(intent_path), "%s/%s", db_dir, IMPORT_INTENT_FILE);
    snprintf(commit_path, sizeof(commit_path), "%s/%s", db_dir, IMPORT_COMMIT_FILE);
    snprintf(games_path, sizeof(games_path), "%s/%s", db_dir, GAMES_DAT);
    snprintf(sessions_path, sizeof(sessions_path), "%s/%s", db_dir, SESSIONS_DAT);

    ImportIntent prep_intent;
    ImportIntent comm_intent;
    memset(&prep_intent, 0, sizeof(prep_intent));
    memset(&comm_intent, 0, sizeof(comm_intent));

    IntentFileState prep_st = tx_read_import_intent_file(intent_path, DB_TX_STATE_PREPARED, &prep_intent);
    IntentFileState comm_st = tx_read_import_intent_file(commit_path, DB_TX_STATE_COMMITTED, &comm_intent);

    if (prep_st == INTENT_FILE_IO_ERR || comm_st == INTENT_FILE_IO_ERR) {
        return DB_TX_ERR_IO;
    }

    /* Case 1: No active import transaction */
    if (prep_st == INTENT_FILE_ABSENT && comm_st == INTENT_FILE_ABSENT) {
        /* Clean any orphaned staging files left by a crash before PREPARED */
        char p[280];
        snprintf(p, sizeof(p), "%s/%s", db_dir, GAMES_IMPORT_TMP);
        tx_safe_remove(p);
        snprintf(p, sizeof(p), "%s/%s", db_dir, SESSIONS_IMPORT_TMP);
        tx_safe_remove(p);
        snprintf(p, sizeof(p), "%s/%s", db_dir, GAMES_PREIMPORT_BAK);
        tx_safe_remove(p);
        snprintf(p, sizeof(p), "%s/%s", db_dir, SESSIONS_PREIMPORT_BAK);
        tx_safe_remove(p);
        return DB_TX_NONE;
    }

    /* Case 2: Valid import.commit present -> CONFIRMED */
    if (comm_st == INTENT_FILE_VALID) {
        if (prep_st == INTENT_FILE_VALID && prep_intent.tx_id != comm_intent.tx_id) {
            if (out_info) snprintf(out_info->details, sizeof(out_info->details), "Mismatched tx_id between import.intent and import.commit");
            return DB_TX_ERR_AMBIGUOUS;
        }
        return tx_complete_committed_import(db_dir, journals_dir, &comm_intent, out_info);
    }

    /* Case 3: import.commit ABSENT -> NOT CONFIRMED (safe ABORT) */
    if (comm_st == INTENT_FILE_ABSENT) {
        if (tx_finalize_cleanup(db_dir) != DB_TX_OK) {
            return DB_TX_ERR_IO;
        }
        if (out_info) {
            snprintf(out_info->details, sizeof(out_info->details),
                     "Aborted uncommitted import; old DB preserved");
        }
        return DB_TX_ABORTED_OLD;
    }

    /* Case 4: import.commit CORRUPT/TRUNCATED */
    if (prep_st == INTENT_FILE_VALID) {
        /* Commit write interrupted: check whether old DB is still untouched */
        int old_intact = 0;
        if (prep_intent.has_preimport_backup == 1U) {
            int g_ok = tx_file_matches_crc(games_path, prep_intent.pre_games_crc, prep_intent.pre_games_size);
            int s_ok = tx_file_matches_crc(sessions_path, prep_intent.pre_sessions_crc, prep_intent.pre_sessions_size);
            if (g_ok < 0 || s_ok < 0) return DB_TX_ERR_IO;
            old_intact = (g_ok == 1 && s_ok == 1);
        } else {
            old_intact = (!tx_file_exists(games_path) && !tx_file_exists(sessions_path));
        }

        if (old_intact) {
            if (tx_finalize_cleanup(db_dir) != DB_TX_OK) {
                return DB_TX_ERR_IO;
            }
            if (out_info) {
                snprintf(out_info->details, sizeof(out_info->details),
                         "Aborted interrupted commit; untouched old DB verified");
            }
            return DB_TX_ABORTED_OLD;
        }
    }

    /* Ambiguous corrupt commit without proof of untouched old DB -> SAFE_DORMANT */
    if (out_info) {
        snprintf(out_info->details, sizeof(out_info->details),
                 "Ambiguous corrupt import.commit; preserving all artifacts");
    }
    return DB_TX_ERR_AMBIGUOUS;
}

/* -------------------------------------------------------------
 *  Consolidation Intent Reconciliation (Priority 2)
 * ------------------------------------------------------------- */

int db_tx_reconcile_consolidation_intent(const char *db_dir, DbTxRecoveryInfo *out_info) {
    if (!db_dir || db_dir[0] == '\0') return DB_TX_ERR_INVALID_ARG;

    char intent_path[280], games_path[280], sessions_path[280];
    char games_tmp[280], sessions_tmp[280];
    snprintf(intent_path, sizeof(intent_path), "%s/consolidation.intent", db_dir);
    snprintf(games_path, sizeof(games_path), "%s/%s", db_dir, GAMES_DAT);
    snprintf(sessions_path, sizeof(sessions_path), "%s/%s", db_dir, SESSIONS_DAT);
    snprintf(games_tmp, sizeof(games_tmp), "%s/%s", db_dir, GAMES_TMP);
    snprintf(sessions_tmp, sizeof(sessions_tmp), "%s/%s", db_dir, SESSIONS_TMP);

    SceUID fd = sceIoOpen(intent_path, PSP_O_RDONLY, 0777);
    if (fd < 0) return DB_TX_NONE;

    u8 raw[64];
    int rd = sceIoRead(fd, raw, 64);
    sceIoClose(fd);

    if (rd != 64 ||
        tx_get_le32(&raw[60]) != db_tx_crc32_le(0, raw, 60) ||
        tx_get_le32(&raw[0]) != DB_TX_CONSOLIDATION_INTENT_MAGIC ||
        tx_get_le16(&raw[6]) != DB_TX_MANIFEST_SIZE) {
        /* Corrupt or truncated consolidation.intent -> abort staging safely */
        tx_safe_remove(games_tmp);
        tx_safe_remove(sessions_tmp);
        tx_safe_remove(intent_path);
        return DB_TX_ABORTED_OLD;
    }

    u32 target_gen = tx_get_le32(&raw[12]);
    u8  tx_state   = raw[16];
    u32 g_crc      = tx_get_le32(&raw[20]);
    u32 s_crc      = tx_get_le32(&raw[24]);
    u32 g_size     = tx_get_le32(&raw[28]);
    u32 s_size     = tx_get_le32(&raw[32]);

    if (tx_state != DB_TX_STATE_COMMITTED) {
        tx_safe_remove(games_tmp);
        tx_safe_remove(sessions_tmp);
        tx_safe_remove(intent_path);
        return DB_TX_ABORTED_OLD;
    }

    int g_dat_ok = tx_file_matches_crc(games_path, g_crc, g_size);
    int g_tmp_ok = tx_file_matches_crc(games_tmp, g_crc, g_size);
    int s_dat_ok = tx_file_matches_crc(sessions_path, s_crc, s_size);
    int s_tmp_ok = tx_file_matches_crc(sessions_tmp, s_crc, s_size);
    if (g_dat_ok < 0 || g_tmp_ok < 0 || s_dat_ok < 0 || s_tmp_ok < 0) {
        return DB_TX_ERR_IO;
    }

    if ((g_dat_ok || g_tmp_ok) && (s_dat_ok || s_tmp_ok)) {
        if (!g_dat_ok) {
            if (tx_promote_file(games_tmp, games_path) != DB_TX_OK) return DB_TX_ERR_IO;
        }
        if (!s_dat_ok) {
            if (tx_promote_file(sessions_tmp, sessions_path) != DB_TX_OK) return DB_TX_ERR_IO;
        }
        if (tx_sync_dir(db_dir) != DB_TX_OK) return DB_TX_ERR_IO;

        if (tx_write_manifest_atomic(db_dir, "consolidation.manifest", DB_TX_CONSOLIDATION_MANIFEST_MAGIC,
                                     target_gen, g_crc, s_crc, g_size, s_size) != DB_TX_OK) {
            return DB_TX_ERR_IO;
        }
        tx_safe_remove(games_tmp);
        tx_safe_remove(sessions_tmp);
        tx_safe_remove(intent_path);
        tx_sync_dir(db_dir);

        if (out_info) {
            out_info->generation_id = target_gen;
            snprintf(out_info->details, sizeof(out_info->details),
                     "Roll-forward consolidation to Gen %u completed", (unsigned int)target_gen);
        }
        return DB_TX_ROLLED_FORWARD;
    }

    /* Staging missing/corrupt on committed consolidation -> abort intent without touching DB */
    tx_safe_remove(games_tmp);
    tx_safe_remove(sessions_tmp);
    tx_safe_remove(intent_path);
    return DB_TX_ABORTED_OLD;
}

int db_tx_reconcile_pending(const char *db_dir,
                            const char *journals_dir,
                            DbTxRecoveryInfo *out_info) {
    /* Priority 1: Import transaction */
    int imp_res = db_tx_recover_import(db_dir, journals_dir, out_info);
    if (imp_res != DB_TX_NONE) {
        /* If import was aborted, still check consolidation.intent (Priority 2) */
        if (imp_res == DB_TX_ABORTED_OLD) {
            int cons_res = db_tx_reconcile_consolidation_intent(db_dir, out_info);
            if (cons_res < 0) return cons_res;
        }
        return imp_res;
    }

    /* Priority 2: Consolidation intent */
    return db_tx_reconcile_consolidation_intent(db_dir, out_info);
}

/* -------------------------------------------------------------
 *  Transactional Import Helpers for Homebrew (data_backup.c)
 * ------------------------------------------------------------- */

int db_tx_snapshot_preimport(const char *db_dir, ImportIntent *out_intent) {
    if (!db_dir || !out_intent) return DB_TX_ERR_INVALID_ARG;

    char games_path[280], sessions_path[280];
    char g_pre[280], s_pre[280];
    snprintf(games_path, sizeof(games_path), "%s/%s", db_dir, GAMES_DAT);
    snprintf(sessions_path, sizeof(sessions_path), "%s/%s", db_dir, SESSIONS_DAT);
    snprintf(g_pre, sizeof(g_pre), "%s/%s", db_dir, GAMES_PREIMPORT_BAK);
    snprintf(s_pre, sizeof(s_pre), "%s/%s", db_dir, SESSIONS_PREIMPORT_BAK);

    out_intent->has_preimport_backup = 0;
    out_intent->pre_games_crc = 0;
    out_intent->pre_sessions_crc = 0;
    out_intent->pre_games_size = 0;
    out_intent->pre_sessions_size = 0;

    if (!tx_file_exists(games_path)) {
        return DB_TX_OK;
    }

    if (tx_copy_file(games_path, g_pre) != DB_TX_OK) {
        tx_safe_remove(g_pre);
        return DB_TX_ERR_IO;
    }

    if (tx_file_exists(sessions_path)) {
        if (tx_copy_file(sessions_path, s_pre) != DB_TX_OK) {
            tx_safe_remove(g_pre);
            tx_safe_remove(s_pre);
            return DB_TX_ERR_IO;
        }
    } else {
        /* Create empty sessions.preimport.bak matching absent/empty sessions.dat */
        if (tx_write_exact_file(s_pre, "", 0) != DB_TX_OK) {
            tx_safe_remove(g_pre);
            tx_safe_remove(s_pre);
            return DB_TX_ERR_IO;
        }
    }

    if (tx_sync_dir(db_dir) != DB_TX_OK) {
        tx_safe_remove(g_pre);
        tx_safe_remove(s_pre);
        return DB_TX_ERR_IO;
    }

    if (db_tx_calc_file_crc(g_pre, &out_intent->pre_games_crc, &out_intent->pre_games_size) != DB_TX_OK ||
        db_tx_calc_file_crc(s_pre, &out_intent->pre_sessions_crc, &out_intent->pre_sessions_size) != DB_TX_OK) {
        tx_safe_remove(g_pre);
        tx_safe_remove(s_pre);
        return DB_TX_ERR_IO;
    }

    out_intent->has_preimport_backup = 1U;
    return DB_TX_OK;
}

int db_tx_abort_staging(const char *db_dir) {
    if (!db_dir || db_dir[0] == '\0') return DB_TX_ERR_INVALID_ARG;

    char intent_path[280], commit_path[280];
    snprintf(intent_path, sizeof(intent_path), "%s/%s", db_dir, IMPORT_INTENT_FILE);
    snprintf(commit_path, sizeof(commit_path), "%s/%s", db_dir, IMPORT_COMMIT_FILE);

    /* Never delete pre-import backups if a PREPARED or COMMITTED transaction exists */
    if (tx_file_exists(intent_path) || tx_file_exists(commit_path)) {
        return DB_TX_ERR_AMBIGUOUS;
    }

    char p[280];
    snprintf(p, sizeof(p), "%s/%s", db_dir, GAMES_IMPORT_TMP);
    tx_safe_remove(p);
    snprintf(p, sizeof(p), "%s/%s", db_dir, SESSIONS_IMPORT_TMP);
    tx_safe_remove(p);
    snprintf(p, sizeof(p), "%s/%s", db_dir, GAMES_PREIMPORT_BAK);
    tx_safe_remove(p);
    snprintf(p, sizeof(p), "%s/%s", db_dir, SESSIONS_PREIMPORT_BAK);
    tx_safe_remove(p);
    return tx_sync_dir(db_dir);
}

int db_tx_execute_staged_import(const char *db_dir,
                                const char *journals_dir,
                                ImportIntent *intent,
                                DbTxRecoveryInfo *out_info) {
    if (!db_dir || !intent) return DB_TX_ERR_INVALID_ARG;

    char g_tmp[280], s_tmp[280];
    char intent_path[280], commit_path[280];
    snprintf(g_tmp, sizeof(g_tmp), "%s/%s", db_dir, GAMES_IMPORT_TMP);
    snprintf(s_tmp, sizeof(s_tmp), "%s/%s", db_dir, SESSIONS_IMPORT_TMP);
    snprintf(intent_path, sizeof(intent_path), "%s/%s", db_dir, IMPORT_INTENT_FILE);
    snprintf(commit_path, sizeof(commit_path), "%s/%s", db_dir, IMPORT_COMMIT_FILE);

    /* 1. Full structural validation BEFORE PREPARED/COMMITTED */
    GameRegistryHeader val_hdr;
    u32 sess_crc = 0;
    u32 sess_count = 0;
    char reason[128] = {0};
    int val_res = db_tx_validate_database_pair(g_tmp, s_tmp, &val_hdr, &sess_crc, &sess_count, reason, sizeof(reason));
    if (val_res != DB_TX_OK) {
        tx_finalize_cleanup(db_dir);
        if (out_info) snprintf(out_info->details, sizeof(out_info->details), "Pre-commit validation failed: %.80s", reason);
        return val_res;
    }

    /* 2. Sync staging files & compute exact disk CRCs */
    if (tx_sync_dir(db_dir) != DB_TX_OK) {
        tx_finalize_cleanup(db_dir);
        return DB_TX_ERR_IO;
    }
    if (db_tx_calc_file_crc(g_tmp, &intent->games_tmp_crc, &intent->games_tmp_size) != DB_TX_OK ||
        db_tx_calc_file_crc(s_tmp, &intent->sessions_tmp_crc, &intent->sessions_tmp_size) != DB_TX_OK) {
        tx_finalize_cleanup(db_dir);
        return DB_TX_ERR_IO;
    }

    /* 3. Write PREPARED (import.intent) — write-once, never overwritten */
    intent->intent_magic = IMPORT_INTENT_MAGIC;
    intent->format_version = IMPORT_INTENT_VER;
    intent->intent_size = IMPORT_INTENT_SIZE;
    intent->creation_timestamp = (u64)time(NULL);
    if (intent->tx_id == 0) {
        u32 tid = (u32)(intent->creation_timestamp & 0xFFFFFFFFULL) ^ intent->games_tmp_crc ^ intent->target_gen_id;
        intent->tx_id = (tid != 0) ? tid : 1U;
    }
    intent->transaction_state = DB_TX_STATE_PREPARED;

    u8 raw_prep[64];
    db_tx_import_intent_pack(intent, raw_prep);
    if (tx_write_exact_file(intent_path, raw_prep, 64) != DB_TX_OK ||
        tx_sync_dir(db_dir) != DB_TX_OK) {
        tx_finalize_cleanup(db_dir);
        return DB_TX_ERR_IO;
    }

    /* 4. Write COMMITTED (import.commit) — separate file preserving import.intent */
    intent->transaction_state = DB_TX_STATE_COMMITTED;
    u8 raw_comm[64];
    db_tx_import_intent_pack(intent, raw_comm);
    if (tx_write_exact_file(commit_path, raw_comm, 64) != DB_TX_OK ||
        tx_sync_dir(db_dir) != DB_TX_OK) {
        /* Commit write failed before touching .dat: safe abort via recover */
        db_tx_recover_import(db_dir, journals_dir, out_info);
        return DB_TX_ERR_IO;
    }

    /* 5. Complete PROMOTING -> PAIR_GATE -> PURGING_JOURNALS -> BINDING_GENERATION -> FINALIZING (F1..F5) */
    int comp_res = tx_complete_committed_import(db_dir, journals_dir, intent, out_info);
    return (comp_res == DB_TX_ROLLED_FORWARD) ? DB_TX_OK : comp_res;
}
