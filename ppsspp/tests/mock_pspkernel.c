/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Mock PSPSDK Kernel Implementation
 * -------------------------------------------------------------
 */

#define NO_MOCK_MALLOC
#include "mock_pspkernel.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>

#define MAX_VFS_FILES 128
#define MAX_VFS_FDS   32
#define MAX_VFS_DIRS  16
#define MAX_FILE_SIZE (2 * 1024 * 1024)

typedef struct {
    char path[256];
    u8 *data;
    size_t size;
    size_t capacity;
    ScePspDateTime mtime;
    int mtime_pinned;
    int is_used;
} VfsFile;

typedef struct {
    int file_idx;
    SceOff offset;
    int flags;
    int is_open;
} VfsFd;

typedef struct {
    char dirname[256];
    int current_idx;
    int is_open;
} VfsDir;

static VfsFile s_files[MAX_VFS_FILES];
static VfsFd   s_fds[MAX_VFS_FDS];
static VfsDir  s_dirs[MAX_VFS_DIRS];

static int    s_fail_open = 0;
static int    s_fail_open_skip = 0;
static int    s_fail_read = 0;
static int    s_fail_read_skip = 0;
static int    s_fail_write = 0;
static int    s_fail_write_skip = 0;
static int    s_fail_close = 0;
static int    s_fail_close_skip = 0;
static size_t s_write_limit = 0;
static int    s_fail_sync = 0;
static int    s_fail_sync_skip = 0;
static int    s_fail_rename = 0;
static int    s_fail_remove = 0;
static int    s_fail_getstat = 0;
static int    s_fail_dopen = 0;
static int    s_fail_dread = 0;
static int    s_fail_rtc = 0;
static int    s_fail_lseek = 0;
static int    s_fail_malloc = 0;
static int    s_fail_malloc_skip = 0;
static u64    s_simulated_tick = 1000000ULL;
static u32    s_mock_buttons = 0;
static void  *s_mock_fb = NULL;
static int    s_mock_fb_width = 512;
static int    s_mock_fb_format = PSP_DISPLAY_PIXEL_FORMAT_8888;

void mock_vfs_reset(void) {
    for (int i = 0; i < MAX_VFS_FILES; i++) {
        if (s_files[i].is_used && s_files[i].data) {
            free(s_files[i].data);
            s_files[i].data = NULL;
        }
        s_files[i].is_used = 0;
        s_files[i].mtime_pinned = 0;
        s_files[i].size = 0;
        s_files[i].capacity = 0;
        s_files[i].path[0] = '\0';
    }
    for (int i = 0; i < MAX_VFS_FDS; i++) {
        s_fds[i].is_open = 0;
    }
    for (int i = 0; i < MAX_VFS_DIRS; i++) {
        s_dirs[i].is_open = 0;
    }
    s_fail_open = 0;
    s_fail_open_skip = 0;
    s_fail_read = 0;
    s_fail_read_skip = 0;
    s_fail_write = 0;
    s_fail_write_skip = 0;
    s_fail_close = 0;
    s_fail_close_skip = 0;
    s_write_limit = 0;
    s_fail_sync = 0;
    s_fail_sync_skip = 0;
    s_fail_rename = 0;
    s_fail_remove = 0;
    s_fail_getstat = 0;
    s_fail_dopen = 0;
    s_fail_dread = 0;
    s_fail_rtc = 0;
    s_fail_lseek = 0;
    s_fail_malloc = 0;
    s_fail_malloc_skip = 0;
    s_simulated_tick = 1000000ULL;
    mock_reset_active_modules();
    mock_thread_evf_reset();
    s_mock_buttons = 0;
    s_mock_fb = NULL;
    s_mock_fb_width = 512;
    s_mock_fb_format = PSP_DISPLAY_PIXEL_FORMAT_8888;
}

static int find_file(const char *path) {
    if (!path) return -1;
    for (int i = 0; i < MAX_VFS_FILES; i++) {
        if (s_files[i].is_used && strcmp(s_files[i].path, path) == 0) {
            return i;
        }
    }
    return -1;
}

static int alloc_file(const char *path) {
    int idx = find_file(path);
    if (idx >= 0) return idx;

    for (int i = 0; i < MAX_VFS_FILES; i++) {
        if (!s_files[i].is_used) {
            s_files[i].is_used = 1;
            strncpy(s_files[i].path, path, sizeof(s_files[i].path) - 1);
            s_files[i].data = (u8 *)malloc(256);
            s_files[i].size = 0;
            s_files[i].capacity = 256;
            s_files[i].mtime.year = 2026;
            s_files[i].mtime.month = 11;
            s_files[i].mtime.day = 18;
            s_files[i].mtime.hour = 21;
            s_files[i].mtime.minute = 0;
            s_files[i].mtime.second = 0;
            return i;
        }
    }
    return -1;
}

int mock_vfs_write_file(const char *path, const void *data, size_t size) {
    int idx = alloc_file(path);
    if (idx < 0) return -1;

    if (s_files[idx].capacity < size) {
        u8 *new_buf = (u8 *)realloc(s_files[idx].data, size + 256);
        if (!new_buf) return -1;
        s_files[idx].data = new_buf;
        s_files[idx].capacity = size + 256;
    }
    if (size > 0 && data) {
        memcpy(s_files[idx].data, data, size);
    }
    s_files[idx].size = size;
    return 0;
}

int mock_vfs_read_file(const char *path, void *data, size_t max_size, size_t *out_size) {
    int idx = find_file(path);
    if (idx < 0) return -1;

    size_t to_copy = s_files[idx].size < max_size ? s_files[idx].size : max_size;
    if (to_copy > 0 && data) {
        memcpy(data, s_files[idx].data, to_copy);
    }
    if (out_size) *out_size = s_files[idx].size;
    return 0;
}

int mock_vfs_file_exists(const char *path) {
    return find_file(path) >= 0;
}

size_t mock_vfs_get_file_size(const char *path) {
    int idx = find_file(path);
    if (idx < 0) return 0;
    return s_files[idx].size;
}

void mock_set_fail_open(int fail) { s_fail_open = fail; }
void mock_set_fail_read(int count) { s_fail_read = count; }
void mock_set_fail_write(int count) { s_fail_write = count; }
void mock_set_fail_close(int count) { s_fail_close = count; s_fail_close_skip = 0; }
void mock_set_fail_close_skip(int skip, int count) { s_fail_close_skip = skip; s_fail_close = count; }
void mock_set_write_limit(size_t limit) { s_write_limit = limit; }
void mock_set_fail_sync(int count) { s_fail_sync = count; s_fail_sync_skip = 0; }
void mock_set_fail_sync_skip(int skip, int count) { s_fail_sync_skip = skip; s_fail_sync = count; }
void mock_set_fail_rename(int fail) { s_fail_rename = fail; }
void mock_set_fail_remove(int fail) { s_fail_remove = fail; }
void mock_set_fail_getstat(int fail) { s_fail_getstat = fail; }
void mock_set_fail_dopen(int fail) { s_fail_dopen = fail; }
void mock_set_fail_dread(int count) { s_fail_dread = count; }
void mock_set_simulated_tick(u64 tick) { s_simulated_tick = tick; }
void mock_set_simulated_mtime(const char *path, u16 year, u8 month, u8 day, u8 hour, u8 minute, u8 second) {
    int idx = find_file(path);
    if (idx >= 0) {
        s_files[idx].mtime.year = year;
        s_files[idx].mtime.month = month;
        s_files[idx].mtime.day = day;
        s_files[idx].mtime.hour = hour;
        s_files[idx].mtime.minute = minute;
        s_files[idx].mtime.second = second;
        s_files[idx].mtime_pinned = 1;
    }
}

SceUID sceIoOpen(const char *file, int flags, SceMode mode) {
    (void)mode;
    if (s_fail_open_skip > 0) {
        s_fail_open_skip--;
    } else if (s_fail_open > 0) {
        s_fail_open--;
        return -1;
    }

    int f_idx = find_file(file);
    if (f_idx < 0) {
        if (flags & PSP_O_CREAT) {
            f_idx = alloc_file(file);
            if (f_idx < 0) return -1;
        } else {
            return -1;
        }
    }

    if (flags & PSP_O_TRUNC) {
        s_files[f_idx].size = 0;
    }

    for (int i = 0; i < MAX_VFS_FDS; i++) {
        if (!s_fds[i].is_open) {
            s_fds[i].is_open = 1;
            s_fds[i].file_idx = f_idx;
            s_fds[i].flags = flags;
            s_fds[i].offset = (flags & PSP_O_APPEND) ? (SceOff)s_files[f_idx].size : 0;
            return (SceUID)(i + 1);
        }
    }
    return -1;
}

int sceIoClose(SceUID fd) {
    int idx = (int)fd - 1;
    if (idx < 0 || idx >= MAX_VFS_FDS || !s_fds[idx].is_open) {
        return -1;
    }
    s_fds[idx].is_open = 0;
    if (s_fail_close_skip > 0) {
        s_fail_close_skip--;
    } else if (s_fail_close > 0) {
        s_fail_close--;
        return -1;
    }
    return 0;
}

int sceIoRead(SceUID fd, void *data, SceSize size) {
    int idx = (int)fd - 1;
    if (idx < 0 || idx >= MAX_VFS_FDS || !s_fds[idx].is_open) return -1;
    if (s_fail_read_skip > 0) {
        s_fail_read_skip--;
    } else if (s_fail_read > 0) {
        s_fail_read--;
        return -1;
    }

    int f_idx = s_fds[idx].file_idx;
    if (s_fds[idx].offset >= (SceOff)s_files[f_idx].size) {
        return 0;
    }

    size_t available = (size_t)(s_files[f_idx].size - s_fds[idx].offset);
    size_t to_read = size < available ? size : available;

    if (to_read > 0 && data) {
        memcpy(data, s_files[f_idx].data + s_fds[idx].offset, to_read);
    }
    s_fds[idx].offset += to_read;
    return (int)to_read;
}

int sceIoWrite(SceUID fd, const void *data, SceSize size) {
    int idx = (int)fd - 1;
    if (idx < 0 || idx >= MAX_VFS_FDS || !s_fds[idx].is_open) return -1;
    if (s_fail_write_skip > 0) {
        s_fail_write_skip--;
    } else if (s_fail_write > 0) {
        s_fail_write--;
        return -1;
    }

    size_t actual_size = size;
    if (s_write_limit > 0 && actual_size > s_write_limit) {
        actual_size = s_write_limit;
    }

    int f_idx = s_fds[idx].file_idx;
    SceOff new_end = s_fds[idx].offset + actual_size;

    if ((size_t)new_end > s_files[f_idx].capacity) {
        size_t new_cap = (size_t)new_end + 512;
        u8 *new_buf = (u8 *)realloc(s_files[f_idx].data, new_cap);
        if (!new_buf) return -1;
        s_files[f_idx].data = new_buf;
        s_files[f_idx].capacity = new_cap;
    }

    if (actual_size > 0 && data) {
        memcpy(s_files[f_idx].data + s_fds[idx].offset, data, actual_size);
    }
    s_fds[idx].offset += actual_size;
    if ((size_t)s_fds[idx].offset > s_files[f_idx].size) {
        s_files[f_idx].size = (size_t)s_fds[idx].offset;
    }
    if (!s_files[f_idx].mtime_pinned) {
        u64 secs = s_simulated_tick / 1000000ULL;
        u64 total_secs = 22ULL * 3600ULL + secs;
        s_files[f_idx].mtime.year        = 2026;
        s_files[f_idx].mtime.month       = 11;
        s_files[f_idx].mtime.day         = (u16)(18 + (total_secs / 86400ULL));
        s_files[f_idx].mtime.hour        = (u16)((total_secs / 3600ULL) % 24ULL);
        s_files[f_idx].mtime.minute      = (u16)((total_secs / 60ULL) % 60ULL);
        s_files[f_idx].mtime.second      = (u16)(total_secs % 60ULL);
        s_files[f_idx].mtime.microsecond = (u32)(s_simulated_tick % 1000000ULL);
    }
    return (int)actual_size;
}

SceOff sceIoLseek(SceUID fd, SceOff offset, int whence) {
    if (s_fail_lseek > 0) {
        s_fail_lseek--;
        return -1;
    }
    int idx = (int)fd - 1;
    if (idx < 0 || idx >= MAX_VFS_FDS || !s_fds[idx].is_open) return -1;

    int f_idx = s_fds[idx].file_idx;
    SceOff target = 0;
    if (whence == PSP_SEEK_SET) {
        target = offset;
    } else if (whence == PSP_SEEK_CUR) {
        target = s_fds[idx].offset + offset;
    } else if (whence == PSP_SEEK_END) {
        target = (SceOff)s_files[f_idx].size + offset;
    } else {
        return -1;
    }

    if (target < 0) target = 0;
    s_fds[idx].offset = target;
    return target;
}

int sceIoRemove(const char *file) {
    if (s_fail_remove) {
        s_fail_remove--;
        return -1;
    }
    int idx = find_file(file);
    if (idx < 0) return -1;

    if (s_files[idx].data) {
        free(s_files[idx].data);
        s_files[idx].data = NULL;
    }
    s_files[idx].is_used = 0;
    s_files[idx].size = 0;
    s_files[idx].capacity = 0;
    s_files[idx].path[0] = '\0';
    return 0;
}

int sceIoRename(const char *oldname, const char *newname) {
    if (s_fail_rename) {
        s_fail_rename--;
        return -1;
    }
    int old_idx = find_file(oldname);
    if (old_idx < 0) return -1;

    int new_idx = find_file(newname);
    if (new_idx >= 0 && new_idx != old_idx) {
        /* Overwrite destination */
        sceIoRemove(newname);
    }
    strncpy(s_files[old_idx].path, newname, sizeof(s_files[old_idx].path) - 1);
    return 0;
}

int sceIoSync(const char *dev, unsigned int flag) {
    (void)dev;
    (void)flag;
    if (s_fail_sync_skip > 0) {
        s_fail_sync_skip--;
        return 0;
    }
    if (s_fail_sync > 0) {
        s_fail_sync--;
        return -1;
    }
    return 0;
}

int sceIoDevctl(const char *dev, unsigned int cmd, void *indata, int inlen, void *outdata, int outlen) {
    (void)dev;
    (void)cmd;
    (void)indata;
    (void)inlen;
    (void)outdata;
    (void)outlen;
    return 0;
}

int sceIoGetstat(const char *file, SceIoStat *stat) {
    if (s_fail_getstat) {
        s_fail_getstat--;
        return -1;
    }
    int idx = find_file(file);
    if (idx < 0) return -1;

    if (stat) {
        memset(stat, 0, sizeof(SceIoStat));
        stat->st_size = (SceOff)s_files[idx].size;
        stat->sce_st_mtime = s_files[idx].mtime;
    }
    return 0;
}

int sceIoMkdir(const char *dir, SceMode mode) {
    (void)dir;
    (void)mode;
    return 0;
}

SceUID sceIoDopen(const char *dirname) {
    if (s_fail_dopen) {
        s_fail_dopen--;
        return -1;
    }
    for (int i = 0; i < MAX_VFS_DIRS; i++) {
        if (!s_dirs[i].is_open) {
            s_dirs[i].is_open = 1;
            strncpy(s_dirs[i].dirname, dirname, sizeof(s_dirs[i].dirname) - 1);
            s_dirs[i].current_idx = 0;
            return (SceUID)(i + 100);
        }
    }
    return -1;
}

int sceIoDread(SceUID fd, SceIoDirent *dir) {
    int d_idx = (int)fd - 100;
    if (d_idx < 0 || d_idx >= MAX_VFS_DIRS || !s_dirs[d_idx].is_open) return -1;
    if (s_fail_dread > 0) {
        s_fail_dread--;
        return -1;
    }

    size_t dlen = strlen(s_dirs[d_idx].dirname);
    while (s_dirs[d_idx].current_idx < MAX_VFS_FILES) {
        int f_idx = s_dirs[d_idx].current_idx++;
        if (s_files[f_idx].is_used) {
            if (strncmp(s_files[f_idx].path, s_dirs[d_idx].dirname, dlen) == 0) {
                const char *rel_name = s_files[f_idx].path + dlen;
                while (*rel_name == '/' || *rel_name == '\\') rel_name++;
                if (*rel_name != '\0') {
                    char child_name[256];
                    const char *slash = strpbrk(rel_name, "/\\");
                    int is_dir = 0;
                    if (slash != NULL) {
                        size_t seg_len = (size_t)(slash - rel_name);
                        if (seg_len >= sizeof(child_name)) seg_len = sizeof(child_name) - 1;
                        memcpy(child_name, rel_name, seg_len);
                        child_name[seg_len] = '\0';
                        is_dir = 1;

                        /* Check if we already returned this directory in an earlier file */
                        int already_seen = 0;
                        for (int prev = 0; prev < f_idx; prev++) {
                            if (s_files[prev].is_used &&
                                strncmp(s_files[prev].path, s_dirs[d_idx].dirname, dlen) == 0) {
                                const char *p_rel = s_files[prev].path + dlen;
                                while (*p_rel == '/' || *p_rel == '\\') p_rel++;
                                const char *p_slash = strpbrk(p_rel, "/\\");
                                if (p_slash != NULL) {
                                    size_t p_len = (size_t)(p_slash - p_rel);
                                    if (p_len == seg_len && strncmp(p_rel, child_name, seg_len) == 0) {
                                        already_seen = 1;
                                        break;
                                    }
                                }
                            }
                        }
                        if (already_seen) {
                            continue;
                        }
                    } else {
                        strncpy(child_name, rel_name, sizeof(child_name) - 1);
                        child_name[sizeof(child_name) - 1] = '\0';
                    }

                    if (dir) {
                        memset(dir, 0, sizeof(SceIoDirent));
                        strncpy(dir->d_name, child_name, sizeof(dir->d_name) - 1);
                        if (is_dir) {
                            dir->d_stat.st_mode = 0040777;
                            dir->d_stat.st_size = 0;
                        } else {
                            dir->d_stat.st_mode = 0100777;
                            dir->d_stat.st_size = (SceOff)s_files[f_idx].size;
                        }
                        dir->d_stat.sce_st_mtime = s_files[f_idx].mtime;
                    }
                    return 1;
                }
            }
        }
    }
    return 0;
}

int sceIoDclose(SceUID fd) {
    int d_idx = (int)fd - 100;
    if (d_idx < 0 || d_idx >= MAX_VFS_DIRS || !s_dirs[d_idx].is_open) return -1;
    s_dirs[d_idx].is_open = 0;
    return 0;
}

void mock_set_fail_rtc(int fail) {
    s_fail_rtc = fail;
}

void mock_set_fail_open_skip(int skip, int count) {
    s_fail_open_skip = skip;
    s_fail_open = count;
}

void mock_set_fail_write_skip(int skip, int count) {
    s_fail_write_skip = skip;
    s_fail_write = count;
}

void mock_set_fail_read_skip(int skip, int count) {
    s_fail_read_skip = skip;
    s_fail_read = count;
}

void mock_set_fail_lseek(int count) {
    s_fail_lseek = count;
}

void mock_set_fail_malloc(int count) {
    s_fail_malloc = count;
}

void mock_set_fail_malloc_skip(int skip, int count) {
    s_fail_malloc_skip = skip;
    s_fail_malloc = count;
}

void *mock_malloc(size_t size) {
    if (s_fail_malloc_skip > 0) {
        s_fail_malloc_skip--;
    } else if (s_fail_malloc > 0) {
        s_fail_malloc--;
        return NULL;
    }
    return malloc(size);
}

void mock_free(void *ptr) {
    free(ptr);
}

int sceRtcGetCurrentTick(u64 *tick) {
    if (s_fail_rtc) return -1;
    if (!tick) return -1;
    *tick = s_simulated_tick;
    return 0;
}

static int s_mock_tz_offset_s = 0;
static u64 s_mock_dst_threshold_tick = 0;
static int s_mock_dst_post_offset_s = 0;

void mock_set_tz_offset_s(int offset_s) {
    s_mock_tz_offset_s = offset_s;
    s_mock_dst_threshold_tick = 0;
    s_mock_dst_post_offset_s = offset_s;
}

void mock_set_dst_rule(u64 threshold_local_tick, int post_offset_s) {
    s_mock_dst_threshold_tick = threshold_local_tick;
    s_mock_dst_post_offset_s = post_offset_s;
}

int mock_tz_get_offset_for_local_tick(u64 local_tick) {
    if (s_mock_dst_threshold_tick > 0 && local_tick >= s_mock_dst_threshold_tick) {
        return s_mock_dst_post_offset_s;
    }
    return s_mock_tz_offset_s;
}

int mock_tz_get_current_offset_s(void) {
    return s_mock_tz_offset_s;
}

#define MAX_MOCK_MODULES 16
static SceKernelModuleInfo s_mock_modules[MAX_MOCK_MODULES];
static int s_mock_module_count = 0;

void mock_set_active_modules(const SceKernelModuleInfo *modules, int count) {
    if (!modules || count <= 0) {
        mock_reset_active_modules();
        return;
    }
    s_mock_module_count = (count < MAX_MOCK_MODULES) ? count : MAX_MOCK_MODULES;
    for (int i = 0; i < s_mock_module_count; i++) {
        memcpy(&s_mock_modules[i], &modules[i], sizeof(SceKernelModuleInfo));
    }
}

void mock_reset_active_modules(void) {
    s_mock_module_count = 0;
    memset(s_mock_modules, 0, sizeof(s_mock_modules));
}

int sceKernelGetModuleIdList(SceUID *readbuf, int readbufsize, int *idcount) {
    if (!readbuf || !idcount || readbufsize < (int)sizeof(SceUID)) return -1;
    int max_can_fit = readbufsize / (int)sizeof(SceUID);
    int count = (s_mock_module_count < max_can_fit) ? s_mock_module_count : max_can_fit;
    for (int i = 0; i < count; i++) {
        readbuf[i] = (SceUID)(i + 1);
    }
    *idcount = count;
    return 0;
}

int sceKernelQueryModuleInfo(SceUID modid, SceKernelModuleInfo *info) {
    if (!info) return -1;
    int idx = (int)modid - 1;
    if (idx < 0 || idx >= s_mock_module_count) return -1;
    memcpy(info, &s_mock_modules[idx], sizeof(SceKernelModuleInfo));
    return 0;
}

#define MAX_MOCK_EVFS 16
typedef struct {
    char name[32];
    u32 pattern;
    int is_created;
} MockEvf;

#define MAX_MOCK_THREADS 16
typedef struct {
    char name[32];
    SceKernelThreadEntry entry;
    int is_created;
    int is_running;
    int is_dormant;
    int exit_status;
} MockThread;

static MockEvf s_evfs[MAX_MOCK_EVFS];
static MockThread s_threads[MAX_MOCK_THREADS];

static int s_fail_evf_create = 0;
static int s_fail_evf_set = 0;
static int s_fail_evf_delete = 0;
static int s_fail_evf_wait = 0;
static int s_fail_thread_create = 0;
static int s_fail_thread_start = 0;
static int s_fail_thread_wait = 0;
static int s_fail_thread_wait_code = 0;
static int s_fail_thread_delete = 0;
static int s_fail_thread_terminate_delete = 0;
static int s_fail_refer_thread_status = 0;
static int s_thread_status_override[MAX_MOCK_THREADS];
static int s_thread_dormant_delays[MAX_MOCK_THREADS];

void mock_thread_evf_reset(void) {
    memset(s_evfs, 0, sizeof(s_evfs));
    memset(s_threads, 0, sizeof(s_threads));
    memset(s_thread_dormant_delays, 0, sizeof(s_thread_dormant_delays));
    memset(s_thread_status_override, 0, sizeof(s_thread_status_override));
    s_fail_evf_create = 0;
    s_fail_evf_set = 0;
    s_fail_evf_delete = 0;
    s_fail_evf_wait = 0;
    s_fail_thread_create = 0;
    s_fail_thread_start = 0;
    s_fail_thread_wait = 0;
    s_fail_thread_wait_code = 0;
    s_fail_thread_delete = 0;
    s_fail_thread_terminate_delete = 0;
    s_fail_refer_thread_status = 0;
}

void mock_set_fail_evf_create(int fail) { s_fail_evf_create = fail; }
void mock_set_fail_evf_set(int fail) { s_fail_evf_set = fail; }
void mock_set_fail_evf_delete(int fail) { s_fail_evf_delete = fail; }
void mock_set_fail_evf_wait(int code) { s_fail_evf_wait = code; }
void mock_set_fail_thread_create(int fail) { s_fail_thread_create = fail; }
void mock_set_fail_thread_start(int fail) { s_fail_thread_start = fail; }
void mock_set_fail_thread_wait(int fail) { s_fail_thread_wait = fail; }
void mock_set_fail_thread_wait_code(int code) { s_fail_thread_wait_code = code; }
void mock_set_fail_thread_delete(int fail) { s_fail_thread_delete = fail; }
void mock_set_fail_thread_terminate_delete(int code) { s_fail_thread_terminate_delete = code; }
void mock_set_fail_refer_thread_status(int code) { s_fail_refer_thread_status = code; }
void mock_set_thread_status_override(SceUID thid, int status) {
    int idx = (int)thid - 1;
    if (idx >= 0 && idx < MAX_MOCK_THREADS) {
        s_thread_status_override[idx] = status;
    }
}
void mock_set_thread_dormant_after_delays(SceUID thid, int delays) {
    int idx = (int)thid - 1;
    if (idx >= 0 && idx < MAX_MOCK_THREADS) {
        s_thread_dormant_delays[idx] = delays;
    }
}

int sceKernelDelayThread(SceUInt usec) {
    (void)usec;
    for (int i = 0; i < MAX_MOCK_THREADS; i++) {
        if (s_thread_dormant_delays[i] > 0) {
            s_thread_dormant_delays[i]--;
            if (s_thread_dormant_delays[i] == 0) {
                s_threads[i].is_running = 0;
                s_threads[i].is_dormant = 1;
                s_thread_status_override[i] = 0;
            }
        }
    }
    return 0;
}

SceUID sceKernelCreateEventFlag(const char *name, int attr, int bits, void *opt) {
    (void)attr;
    (void)opt;
    if (s_fail_evf_create) return -1;
    for (int i = 0; i < MAX_MOCK_EVFS; i++) {
        if (!s_evfs[i].is_created) {
            s_evfs[i].is_created = 1;
            s_evfs[i].pattern = (u32)bits;
            if (name) strncpy(s_evfs[i].name, name, sizeof(s_evfs[i].name) - 1);
            return (SceUID)(i + 1);
        }
    }
    return -1;
}

int sceKernelSetEventFlag(SceUID evid, u32 bits) {
    if (s_fail_evf_set) return -1;
    int idx = (int)evid - 1;
    if (idx < 0 || idx >= MAX_MOCK_EVFS || !s_evfs[idx].is_created) return -1;
    s_evfs[idx].pattern |= bits;
    return 0;
}

int sceKernelClearEventFlag(SceUID evid, u32 bits) {
    int idx = (int)evid - 1;
    if (idx < 0 || idx >= MAX_MOCK_EVFS || !s_evfs[idx].is_created) return -1;
    s_evfs[idx].pattern &= ~bits;
    return 0;
}

int sceKernelWaitEventFlag(SceUID evid, u32 bits, u32 wait, u32 *outBits, SceUInt *timeout) {
    return sceKernelWaitEventFlagCB(evid, bits, wait, outBits, timeout);
}

int sceKernelWaitEventFlagCB(SceUID evid, u32 bits, u32 wait, u32 *outBits, SceUInt *timeout) {
    (void)timeout;
    if (s_fail_evf_wait) return s_fail_evf_wait;
    int idx = (int)evid - 1;
    if (idx < 0 || idx >= MAX_MOCK_EVFS || !s_evfs[idx].is_created) return SCE_KERNEL_ERROR_UNKNOWN_EVFID;

    if (s_evfs[idx].pattern & bits) {
        if (outBits) *outBits = (s_evfs[idx].pattern & bits);
        if (wait & PSP_EVENT_WAITCLEAR) {
            s_evfs[idx].pattern &= ~bits;
        }
        return 0;
    }
    return SCE_KERNEL_ERROR_WAIT_TIMEOUT;
}

int sceKernelDeleteEventFlag(SceUID evid) {
    if (s_fail_evf_delete) return -1;
    int idx = (int)evid - 1;
    if (idx < 0 || idx >= MAX_MOCK_EVFS || !s_evfs[idx].is_created) return -1;
    s_evfs[idx].is_created = 0;
    s_evfs[idx].pattern = 0;
    return 0;
}

SceUID sceKernelCreateThread(const char *name, SceKernelThreadEntry entry, int initPriority,
                             int stackSize, SceUInt attr, void *option) {
    (void)initPriority;
    (void)stackSize;
    (void)attr;
    (void)option;
    if (s_fail_thread_create) return -1;
    for (int i = 0; i < MAX_MOCK_THREADS; i++) {
        if (!s_threads[i].is_created) {
            s_threads[i].is_created = 1;
            s_threads[i].is_running = 0;
            s_threads[i].is_dormant = 0;
            s_threads[i].exit_status = 0;
            s_threads[i].entry = entry;
            if (name) strncpy(s_threads[i].name, name, sizeof(s_threads[i].name) - 1);
            return (SceUID)(i + 1);
        }
    }
    return -1;
}

int sceKernelStartThread(SceUID thid, SceSize arglen, void *argp) {
    (void)arglen;
    (void)argp;
    if (s_fail_thread_start) return -1;
    int idx = (int)thid - 1;
    if (idx < 0 || idx >= MAX_MOCK_THREADS || !s_threads[idx].is_created) return -1;
    s_threads[idx].is_running = 1;
    s_threads[idx].is_dormant = 0;
    return 0;
}

int sceKernelWaitThreadEnd(SceUID thid, SceUInt *timeout) {
    (void)timeout;
    if (s_fail_thread_wait_code) return s_fail_thread_wait_code;
    if (s_fail_thread_wait) return -1;
    int idx = (int)thid - 1;
    if (idx < 0 || idx >= MAX_MOCK_THREADS || !s_threads[idx].is_created) {
        return SCE_KERNEL_ERROR_ILLEGAL_THID;
    }
    s_threads[idx].is_running = 0;
    s_threads[idx].is_dormant = 1;
    return 0;
}

int sceKernelGetThreadExitStatus(SceUID thid) {
    int idx = (int)thid - 1;
    if (idx < 0 || idx >= MAX_MOCK_THREADS || !s_threads[idx].is_created) {
        return SCE_KERNEL_ERROR_UNKNOWN_THID;
    }
    if (s_threads[idx].is_dormant) {
        return s_threads[idx].exit_status;
    }
    return SCE_KERNEL_ERROR_NOT_DORMANT;
}

int sceKernelDeleteThread(SceUID thid) {
    if (s_fail_thread_delete) return (s_fail_thread_delete < 0 ? s_fail_thread_delete : -s_fail_thread_delete);
    int idx = (int)thid - 1;
    if (idx < 0 || idx >= MAX_MOCK_THREADS || !s_threads[idx].is_created) {
        return SCE_KERNEL_ERROR_ILLEGAL_THID;
    }
    int is_stopped = s_threads[idx].is_dormant || (s_thread_status_override[idx] & (PSP_THREAD_STOPPED | PSP_THREAD_KILLED));
    if (s_threads[idx].is_running && !is_stopped) {
        return SCE_KERNEL_ERROR_NOT_DORMANT;
    }
    s_threads[idx].is_created = 0;
    s_threads[idx].is_running = 0;
    s_threads[idx].is_dormant = 0;
    return 0;
}

int sceKernelTerminateDeleteThread(SceUID thid) {
    if (s_fail_thread_terminate_delete != 0) {
        return s_fail_thread_terminate_delete;
    }
    int idx = (int)thid - 1;
    if (idx < 0 || idx >= MAX_MOCK_THREADS || !s_threads[idx].is_created) {
        return SCE_KERNEL_ERROR_UNKNOWN_THID;
    }
    s_threads[idx].is_created = 0;
    s_threads[idx].is_running = 0;
    s_threads[idx].is_dormant = 0;
    return 0;
}

int sceKernelReferThreadStatus(SceUID thid, SceKernelThreadInfo *info) {
    if (s_fail_refer_thread_status) return s_fail_refer_thread_status;
    if (!info) return -1;
    int idx = (int)thid - 1;
    if (idx < 0 || idx >= MAX_MOCK_THREADS || !s_threads[idx].is_created) {
        return SCE_KERNEL_ERROR_UNKNOWN_THID;
    }
    memset(info, 0, sizeof(SceKernelThreadInfo));
    info->size = sizeof(SceKernelThreadInfo);
    strncpy(info->name, s_threads[idx].name, sizeof(info->name) - 1);
    if (s_thread_status_override[idx] != 0) {
        info->status = s_thread_status_override[idx];
    } else if (s_threads[idx].is_dormant) {
        info->status = PSP_THREAD_STOPPED;
    } else if (s_threads[idx].is_running) {
        info->status = PSP_THREAD_RUNNING;
    } else {
        info->status = PSP_THREAD_READY;
    }
    info->exitStatus = s_threads[idx].exit_status;
    return 0;
}

void mock_ctrl_set_buttons(u32 buttons) {
    s_mock_buttons = buttons;
}

int sceCtrlPeekBufferPositive(SceCtrlData *pad_data, int count) {
    if (!pad_data || count <= 0) return -1;
    pad_data->Buttons = s_mock_buttons;
    pad_data->Lx = 128;
    pad_data->Ly = 128;
    pad_data->TimeStamp = 0;
    return count;
}

void mock_display_set_framebuf(void *topaddr, int bufferwidth, int pixelformat) {
    s_mock_fb = topaddr;
    s_mock_fb_width = bufferwidth;
    s_mock_fb_format = pixelformat;
}

int sceDisplayGetFrameBuf(void **topaddr, int *bufferwidth, int *pixelformat, int sync) {
    (void)sync;
    if (topaddr) *topaddr = s_mock_fb;
    if (bufferwidth) *bufferwidth = s_mock_fb_width;
    if (pixelformat) *pixelformat = s_mock_fb_format;
    return 0;
}

int sceDisplayWaitVblankStart(void) {
    return 0;
}

/* Mock GE Implementation */
static int s_mock_ge_draw_sync_res = 0;
static int s_mock_ge_save_ctx_res = 0;
static int s_mock_ge_enqueue_res = 1;
static int s_mock_ge_list_sync_res = 0;
static int s_mock_ge_dequeue_res = 0;
static int s_mock_ge_restore_ctx_res = 0;

static int s_mock_ge_save_ctx_calls = 0;
static int s_mock_ge_restore_ctx_calls = 0;
static int s_mock_ge_enqueue_calls = 0;
static int s_mock_ge_dequeue_calls = 0;
static int s_mock_ge_list_sync_calls = 0;
static int s_mock_ge_draw_sync_calls = 0;

static PspGeListArgs s_mock_ge_last_list_args;
static int s_mock_ge_has_last_list_args = 0;

void mock_ge_reset(void) {
    s_mock_ge_draw_sync_res = 0;
    s_mock_ge_save_ctx_res = 0;
    s_mock_ge_enqueue_res = 1;
    s_mock_ge_list_sync_res = 0;
    s_mock_ge_dequeue_res = 0;
    s_mock_ge_restore_ctx_res = 0;

    s_mock_ge_save_ctx_calls = 0;
    s_mock_ge_restore_ctx_calls = 0;
    s_mock_ge_enqueue_calls = 0;
    s_mock_ge_dequeue_calls = 0;
    s_mock_ge_list_sync_calls = 0;
    s_mock_ge_draw_sync_calls = 0;

    memset(&s_mock_ge_last_list_args, 0, sizeof(s_mock_ge_last_list_args));
    s_mock_ge_has_last_list_args = 0;
}

void mock_ge_set_draw_sync_result(int res) { s_mock_ge_draw_sync_res = res; }
void mock_ge_set_save_context_result(int res) { s_mock_ge_save_ctx_res = res; }
void mock_ge_set_enqueue_result(int dlid) { s_mock_ge_enqueue_res = dlid; }
void mock_ge_set_list_sync_result(int res) { s_mock_ge_list_sync_res = res; }
void mock_ge_set_dequeue_result(int res) { s_mock_ge_dequeue_res = res; }
void mock_ge_set_restore_context_result(int res) { s_mock_ge_restore_ctx_res = res; }

int  mock_ge_get_save_context_calls(void) { return s_mock_ge_save_ctx_calls; }
int  mock_ge_get_restore_context_calls(void) { return s_mock_ge_restore_ctx_calls; }
int  mock_ge_get_enqueue_calls(void) { return s_mock_ge_enqueue_calls; }
int  mock_ge_get_dequeue_calls(void) { return s_mock_ge_dequeue_calls; }
int  mock_ge_get_list_sync_calls(void) { return s_mock_ge_list_sync_calls; }
int  mock_ge_get_draw_sync_calls(void) { return s_mock_ge_draw_sync_calls; }

const PspGeListArgs *mock_ge_get_last_list_args(void) {
    return s_mock_ge_has_last_list_args ? &s_mock_ge_last_list_args : NULL;
}

int sceGeSaveContext(PspGeContext *context) {
    (void)context;
    s_mock_ge_save_ctx_calls++;
    return s_mock_ge_save_ctx_res;
}

int sceGeRestoreContext(PspGeContext *context) {
    (void)context;
    s_mock_ge_restore_ctx_calls++;
    return s_mock_ge_restore_ctx_res;
}

int sceGeListEnQueue(const void *list, void *stall, int cbid, PspGeListArgs *arg) {
    (void)list; (void)stall; (void)cbid;
    if (arg) {
        s_mock_ge_last_list_args = *arg;
        s_mock_ge_has_last_list_args = 1;
    } else {
        s_mock_ge_has_last_list_args = 0;
    }
    s_mock_ge_enqueue_calls++;
    return s_mock_ge_enqueue_res;
}

int sceGeListSync(int dlid, int mode) {
    (void)dlid; (void)mode;
    s_mock_ge_list_sync_calls++;
    return s_mock_ge_list_sync_res;
}

int sceGeDrawSync(int mode) {
    (void)mode;
    s_mock_ge_draw_sync_calls++;
    return s_mock_ge_draw_sync_res;
}

int sceGeListDeQueue(int dlid) {
    (void)dlid;
    s_mock_ge_dequeue_calls++;
    return s_mock_ge_dequeue_res;
}

/* Mock Semaphore Implementation */
#define MAX_MOCK_SEMAS 8
static int s_mock_sema_used[MAX_MOCK_SEMAS];
static int s_mock_sema_count[MAX_MOCK_SEMAS];
static int s_mock_sema_max[MAX_MOCK_SEMAS];
static int s_mock_sema_fail_create = 0;
static int s_mock_sema_force_busy = 0;
static int s_mock_sema_delete_count = 0;

void mock_sema_reset(void) {
    memset(s_mock_sema_used, 0, sizeof(s_mock_sema_used));
    memset(s_mock_sema_count, 0, sizeof(s_mock_sema_count));
    memset(s_mock_sema_max, 0, sizeof(s_mock_sema_max));
    s_mock_sema_fail_create = 0;
    s_mock_sema_force_busy = 0;
    s_mock_sema_delete_count = 0;
}

void mock_sema_set_fail_create(int fail) {
    s_mock_sema_fail_create = fail ? 1 : 0;
}

void mock_sema_force_busy(int busy) {
    s_mock_sema_force_busy = busy ? 1 : 0;
}

int mock_sema_get_delete_count(void) {
    return s_mock_sema_delete_count;
}

SceUID sceKernelCreateSema(const char *name, SceUInt attr, int initVal, int maxVal, void *option) {
    (void)name; (void)attr; (void)option;
    if (s_mock_sema_fail_create) {
        return -1;
    }
    for (int i = 0; i < MAX_MOCK_SEMAS; i++) {
        if (!s_mock_sema_used[i]) {
            s_mock_sema_used[i] = 1;
            s_mock_sema_count[i] = initVal;
            s_mock_sema_max[i] = (maxVal > 0) ? maxVal : 1;
            return (SceUID)(i + 1);
        }
    }
    return -1;
}

int sceKernelDeleteSema(SceUID semaid) {
    int idx = (int)semaid - 1;
    if (idx < 0 || idx >= MAX_MOCK_SEMAS || !s_mock_sema_used[idx]) {
        return -1;
    }
    s_mock_sema_used[idx] = 0;
    s_mock_sema_count[idx] = 0;
    s_mock_sema_delete_count++;
    return 0;
}

int sceKernelWaitSema(SceUID semaid, int signal, SceUInt *timeout) {
    (void)timeout;
    return sceKernelPollSema(semaid, signal);
}

int sceKernelPollSema(SceUID semaid, int signal) {
    int idx = (int)semaid - 1;
    if (idx < 0 || idx >= MAX_MOCK_SEMAS || !s_mock_sema_used[idx] || signal <= 0) {
        return -1;
    }
    if (s_mock_sema_force_busy || s_mock_sema_count[idx] < signal) {
        return SCE_KERNEL_ERROR_WAIT_TIMEOUT;
    }
    s_mock_sema_count[idx] -= signal;
    return 0;
}

int sceKernelSignalSema(SceUID semaid, int signal) {
    int idx = (int)semaid - 1;
    if (idx < 0 || idx >= MAX_MOCK_SEMAS || !s_mock_sema_used[idx] || signal <= 0) {
        return -1;
    }
    s_mock_sema_count[idx] += signal;
    if (s_mock_sema_count[idx] > s_mock_sema_max[idx]) {
        s_mock_sema_count[idx] = s_mock_sema_max[idx];
    }
    return 0;
}
