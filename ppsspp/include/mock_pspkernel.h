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

/* Mock Event Flag constants */
#define PSP_EVENT_WAITINCMP    0x0000
#define PSP_EVENT_WAITMULTIPLE 0x0200
#define PSP_EVENT_WAITAND      0x0000
#define PSP_EVENT_WAITOR       0x0001
#define PSP_EVENT_WAITCLEARALL 0x0010
#define PSP_EVENT_WAITCLEAR    0x0020

#define PSP_THREAD_RUNNING     1
#define PSP_THREAD_READY       2
#define PSP_THREAD_WAITING     4
#define PSP_THREAD_SUSPEND     8
#define PSP_THREAD_STOPPED     16
#define PSP_THREAD_KILLED      32

#define SCE_KERNEL_ERROR_ALREADY_STOPPED ((int)0x80020135)
#define SCE_KERNEL_ERROR_CAN_NOT_STOP    ((int)0x80020136)
#define SCE_KERNEL_ERROR_NOT_STOPPED     ((int)0x80020137)
#define SCE_KERNEL_ERROR_NOT_REMOVABLE   ((int)0x80020138)

#define SCE_KERNEL_ERROR_ILLEGAL_THID ((int)0x80020197)
#define SCE_KERNEL_ERROR_UNKNOWN_THID ((int)0x80020198)
#define SCE_KERNEL_ERROR_UNKNOWN_EVFID ((int)0x8002019A)
#define SCE_KERNEL_ERROR_NOT_DORMANT  ((int)0x800201A4)
#define SCE_KERNEL_ERROR_NOT_SUSPEND  ((int)0x800201A5)
#define SCE_KERNEL_ERROR_NOT_WAIT     ((int)0x800201A6)
#define SCE_KERNEL_ERROR_CAN_NOT_WAIT ((int)0x800201A7)
#define SCE_KERNEL_ERROR_WAIT_TIMEOUT ((int)0x800201A8)
#define SCE_KERNEL_ERROR_WAIT_CANCEL  ((int)0x800201A9)
#define SCE_KERNEL_ERROR_RELEASE_WAIT ((int)0x800201AA)
#define SCE_KERNEL_ERROR_WAIT_DELETE  ((int)0x800201AB)
#define SCE_KERNEL_ERROR_ASYNC_BUSY   ((int)0x80020329)

typedef int (*SceKernelThreadEntry)(SceSize args, void *argp);

typedef struct SceKernelThreadInfo {
    SceSize     size;
    char        name[32];
    SceUInt     attr;
    int         status;
    SceKernelThreadEntry entry;
    void *      stack;
    int         stackSize;
    void *      gpReg;
    int         initPriority;
    int         currentPriority;
    int         waitType;
    SceUID      waitId;
    int         wakeupCount;
    int         exitStatus;
    u64         runClocks;
    SceUInt     intrPreemptCount;
    SceUInt     threadPreemptCount;
    SceUInt     releaseCount;
} SceKernelThreadInfo;

/* Mock PSP Kernel Functions */
SceUID sceIoOpen(const char *file, int flags, SceMode mode);
int    sceIoClose(SceUID fd);
int    sceIoRead(SceUID fd, void *data, SceSize size);
int    sceIoWrite(SceUID fd, const void *data, SceSize size);
SceOff sceIoLseek(SceUID fd, SceOff offset, int whence);
int    sceIoRemove(const char *file);
int    sceIoRename(const char *oldname, const char *newname);
int    sceIoSync(const char *dev, unsigned int flag);
int    sceIoDevctl(const char *dev, unsigned int cmd, void *indata, int inlen, void *outdata, int outlen);
int    sceIoGetstat(const char *file, SceIoStat *stat);
int    sceIoMkdir(const char *dir, SceMode mode);
SceUID sceIoDopen(const char *dirname);
int    sceIoDread(SceUID fd, SceIoDirent *dir);
int    sceIoDclose(SceUID fd);
int    sceRtcGetCurrentTick(u64 *tick);
int    sceKernelGetModuleIdList(SceUID *readbuf, int readbufsize, int *idcount);
int    sceKernelQueryModuleInfo(SceUID modid, SceKernelModuleInfo *info);

/* Mock Thread and Event Flag APIs */
SceUID sceKernelCreateEventFlag(const char *name, int attr, int bits, void *opt);
int    sceKernelSetEventFlag(SceUID evid, u32 bits);
int    sceKernelClearEventFlag(SceUID evid, u32 bits);
int    sceKernelWaitEventFlag(SceUID evid, u32 bits, u32 wait, u32 *outBits, SceUInt *timeout);
int    sceKernelWaitEventFlagCB(SceUID evid, u32 bits, u32 wait, u32 *outBits, SceUInt *timeout);
int    sceKernelDeleteEventFlag(SceUID evid);

SceUID sceKernelCreateThread(const char *name, SceKernelThreadEntry entry, int initPriority,
                             int stackSize, SceUInt attr, void *option);
int    sceKernelStartThread(SceUID thid, SceSize arglen, void *argp);
int    sceKernelWaitThreadEnd(SceUID thid, SceUInt *timeout);
int    sceKernelDeleteThread(SceUID thid);
int    sceKernelTerminateDeleteThread(SceUID thid);
int    sceKernelDelayThread(SceUInt usec);
int    sceKernelGetThreadExitStatus(SceUID thid);
int    sceKernelReferThreadStatus(SceUID thid, SceKernelThreadInfo *info);

/* Mock Testing & Failure Injection API */
void   mock_set_active_modules(const SceKernelModuleInfo *modules, int count);
void   mock_reset_active_modules(void);
void   mock_set_tz_offset_s(int offset_s);
void   mock_set_dst_rule(u64 threshold_local_tick, int post_offset_s);
int    mock_tz_get_offset_for_local_tick(u64 local_tick);
int    mock_tz_get_current_offset_s(void);
void   mock_vfs_reset(void);
int    mock_vfs_write_file(const char *path, const void *data, size_t size);
int    mock_vfs_read_file(const char *path, void *data, size_t max_size, size_t *out_size);
int    mock_vfs_file_exists(const char *path);
size_t mock_vfs_get_file_size(const char *path);

void   mock_thread_evf_reset(void);
void   mock_set_fail_evf_create(int fail);
void   mock_set_fail_evf_set(int fail);
void   mock_set_fail_evf_delete(int fail);
void   mock_set_fail_evf_wait(int code);
void   mock_set_fail_thread_create(int fail);
void   mock_set_fail_thread_start(int fail);
void   mock_set_fail_thread_wait(int fail);
void   mock_set_fail_thread_wait_code(int code);
void   mock_set_fail_thread_delete(int fail);
void   mock_set_fail_thread_terminate_delete(int code);
void   mock_set_thread_dormant_after_delays(SceUID thid, int delays);
void   mock_set_fail_refer_thread_status(int code);
void   mock_set_thread_status_override(SceUID thid, int status);

void   mock_set_fail_open(int fail);
void   mock_set_fail_open_skip(int skip, int count);
void   mock_set_fail_read(int count);
void   mock_set_fail_write(int count);
void   mock_set_fail_close(int count);
void   mock_set_fail_close_skip(int skip, int count);
void   mock_set_fail_write_skip(int skip, int count);
void   mock_set_write_limit(size_t limit);
void   mock_set_fail_sync(int count);
void   mock_set_fail_sync_skip(int skip, int count);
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

/* Mock Controller Definitions */
#define PSP_CTRL_SELECT    0x00000001
#define PSP_CTRL_START     0x00000008
#define PSP_CTRL_UP        0x00000010
#define PSP_CTRL_RIGHT     0x00000020
#define PSP_CTRL_DOWN      0x00000040
#define PSP_CTRL_LEFT      0x00000080
#define PSP_CTRL_LTRIGGER  0x00000100
#define PSP_CTRL_RTRIGGER  0x00000200
#define PSP_CTRL_TRIANGLE  0x00001000
#define PSP_CTRL_CIRCLE    0x00002000
#define PSP_CTRL_CROSS     0x00004000
#define PSP_CTRL_SQUARE    0x00008000

typedef struct {
    u32 TimeStamp;
    u32 Buttons;
    u8  Lx;
    u8  Ly;
    u8  Rsrv[6];
} SceCtrlData;

int  sceCtrlPeekBufferPositive(SceCtrlData *pad_data, int count);
void mock_ctrl_set_buttons(u32 buttons);

/* Mock Display Definitions */
#define PSP_DISPLAY_SETBUF_IMMEDIATE 0
#define PSP_DISPLAY_SETBUF_NEXTFRAME 1

#define PSP_DISPLAY_PIXEL_FORMAT_565  0
#define PSP_DISPLAY_PIXEL_FORMAT_5551 1
#define PSP_DISPLAY_PIXEL_FORMAT_4444 2
#define PSP_DISPLAY_PIXEL_FORMAT_8888 3

int  sceDisplayGetFrameBuf(void **topaddr, int *bufferwidth, int *pixelformat, int sync);
int  sceDisplayWaitVblankStart(void);
void mock_display_set_framebuf(void *topaddr, int bufferwidth, int pixelformat);

/* Mock Semaphore Definitions */
SceUID sceKernelCreateSema(const char *name, SceUInt attr, int initVal, int maxVal, void *option);
int    sceKernelDeleteSema(SceUID semaid);
int    sceKernelWaitSema(SceUID semaid, int signal, SceUInt *timeout);
int    sceKernelPollSema(SceUID semaid, int signal);
int    sceKernelSignalSema(SceUID semaid, int signal);

void   mock_sema_reset(void);
void   mock_sema_set_fail_create(int fail);
void   mock_sema_force_busy(int busy);
int    mock_sema_get_delete_count(void);

/* Mock GE Definitions */
typedef struct {
    unsigned int context[128];
} PspGeContext;

typedef struct PspGeListArgs {
    unsigned int size;
    PspGeContext* context;
    u32 numStacks;
    void *stacks;
} PspGeListArgs;

int  sceGeSaveContext(PspGeContext *context);
int  sceGeRestoreContext(PspGeContext *context);
int  sceGeListEnQueue(const void *list, void *stall, int cbid, PspGeListArgs *arg);
int  sceGeListSync(int dlid, int mode);
int  sceGeDrawSync(int mode);
int  sceGeListDeQueue(int dlid);

void mock_ge_reset(void);
void mock_ge_set_draw_sync_result(int res);
void mock_ge_set_save_context_result(int res);
void mock_ge_set_enqueue_result(int dlid);
void mock_ge_set_list_sync_result(int res);
void mock_ge_set_dequeue_result(int res);
void mock_ge_set_restore_context_result(int res);
int  mock_ge_get_save_context_calls(void);
int  mock_ge_get_restore_context_calls(void);
int  mock_ge_get_enqueue_calls(void);
int  mock_ge_get_dequeue_calls(void);
int  mock_ge_get_list_sync_calls(void);
int  mock_ge_get_draw_sync_calls(void);
const PspGeListArgs *mock_ge_get_last_list_args(void);

static inline void sceKernelDcacheWritebackRange(const void *p, unsigned int size) {
    (void)p; (void)size;
}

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
