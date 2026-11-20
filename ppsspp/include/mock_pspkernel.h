#ifndef _MOCK_PSPKERNEL_H_
#define _MOCK_PSPKERNEL_H_

/**
 * -------------------------------------------------------------
 *  GameDiary PPSSPP — Host Unit Test Mock PSPSDK Kernel Interface
 * -------------------------------------------------------------
 */

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef uint8_t   u8;
typedef uint16_t  u16;
typedef uint32_t  u32;
typedef uint64_t  u64;
typedef int8_t    s8;
typedef int16_t   s16;
typedef int32_t   s32;
typedef int64_t   s64;
typedef int32_t   SceUID;
typedef int64_t   SceOff;
typedef uint32_t  SceSize;
typedef uint32_t  SceUInt;
typedef uint32_t  SceMode;

#define PSP_O_RDONLY    0x0001
#define PSP_O_WRONLY    0x0002
#define PSP_O_RDWR      0x0003
#define PSP_O_NBLOCK    0x0004
#define PSP_O_DIROPEN   0x0008
#define PSP_O_APPEND    0x0100
#define PSP_O_CREAT     0x0200
#define PSP_O_TRUNC     0x0400

#define PSP_SEEK_SET    0
#define PSP_SEEK_CUR    1
#define PSP_SEEK_END    2

typedef struct {
    u16 year;
    u16 month;
    u16 day;
    u16 hour;
    u16 minute;
    u16 second;
    u32 microsecond;
} ScePspDateTime;

typedef struct {
    SceMode st_mode;
    unsigned int st_attr;
    SceOff st_size;
    ScePspDateTime sce_st_ctime;
    ScePspDateTime sce_st_atime;
    ScePspDateTime sce_st_mtime;
    unsigned int st_private[6];
} SceIoStat;

typedef struct {
    SceIoStat d_stat;
    char d_name[256];
    void *d_private;
    int dummy;
} SceIoDirent;

typedef struct {
    SceSize size;
    char name[28];
    u16 attribute;
    u8 version[2];
    u32 text_addr;
    u32 text_size;
    u32 data_size;
    u32 bss_size;
    u32 nsegment;
    u32 segmentaddr[4];
    u32 segmentsize[4];
    u32 entry_addr;
    u32 gp_value;
    u32 text_addr_align;
    u32 data_addr_align;
} SceKernelModuleInfo;

/* Mock PSP Kernel Functions */
SceUID sceIoOpen(const char *file, int flags, SceMode mode);
int    sceIoClose(SceUID fd);
int    sceIoRead(SceUID fd, void *data, SceSize size);
int    sceIoWrite(SceUID fd, const void *data, SceSize size);
SceOff sceIoLseek(SceUID fd, SceOff offset, int whence);
int    sceIoRemove(const char *file);
int    sceIoRename(const char *oldname, const char *newname);
int    sceIoSync(const char *dev, unsigned int flag);
int    sceIoGetstat(const char *file, SceIoStat *stat);
int    sceIoMkdir(const char *dir, SceMode mode);
SceUID sceIoDopen(const char *dirname);
int    sceIoDread(SceUID fd, SceIoDirent *dir);
int    sceIoDclose(SceUID fd);
int    sceRtcGetCurrentTick(u64 *tick);
int    sceKernelGetModuleIdList(SceUID *readbuf, int readbufsize, int *idcount);
int    sceKernelQueryModuleInfo(SceUID modid, SceKernelModuleInfo *info);

/* Mock Testing & Failure Injection API */
void   mock_set_active_modules(const SceKernelModuleInfo *modules, int count);
void   mock_reset_active_modules(void);
void   mock_vfs_reset(void);
int    mock_vfs_write_file(const char *path, const void *data, size_t size);
int    mock_vfs_read_file(const char *path, void *data, size_t max_size, size_t *out_size);
int    mock_vfs_file_exists(const char *path);
size_t mock_vfs_get_file_size(const char *path);

void   mock_set_fail_open(int fail);
void   mock_set_fail_open_skip(int skip, int count);
void   mock_set_fail_read(int count);
void   mock_set_fail_write(int count);
void   mock_set_fail_write_skip(int skip, int count);
void   mock_set_write_limit(size_t limit);
void   mock_set_fail_sync(int count);
void   mock_set_fail_rename(int fail);
void   mock_set_fail_remove(int fail);
void   mock_set_fail_getstat(int fail);
void   mock_set_fail_dopen(int fail);
void   mock_set_fail_dread(int count);
void   mock_set_fail_rtc(int fail);
void   mock_set_fail_lseek(int count);
void   mock_set_fail_malloc(int count);
void   mock_set_fail_malloc_skip(int skip, int count);
void   mock_set_simulated_tick(u64 tick);
void   mock_set_simulated_mtime(const char *path, u16 year, u8 month, u8 day, u8 hour, u8 minute, u8 second);

void  *mock_malloc(size_t size);
void   mock_free(void *ptr);

#ifndef NO_MOCK_MALLOC
#define malloc mock_malloc
#define free mock_free
#endif

#ifdef __cplusplus
}
#endif

#endif /* _MOCK_PSPKERNEL_H_ */
