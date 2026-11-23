/*
 * -------------------------------------------------------------
 *  GameDiary
 *  Playtime Tracking System for the PlayStation Portable (PSP)
 *
 *  Developed by OniMock
 *  © 2026 OniMock. All rights reserved.
 * -------------------------------------------------------------
 * 
 * compat_select.c - Robust POSIX select() replacement for PPSSPP
 * 
 * Addresses:
 * 1. FD_SETSIZE boundary enforcement (Newlib FD_SETSIZE = 64).
 * 2. Strict POSIX distinct descriptor counting (no double counting).
 * 3. Exact __descriptormap access matching PSPSDK libcglue ABI.
 * 4. Error code mapping and sceNetInetGetErrno() propagation.
 * 5. Full POSIX semantics (n=0 timer, timeout={0,0}, timeout=NULL, EBADF, EINVAL).
 * 6. Native 32-byte (256-bit) SceNetInetFdSet buffers for sceNetInetSelect,
 *    preventing 24-byte stack buffer overflows on PPSSPP.
 */

#include <string.h>
#include <errno.h>
#include <sys/select.h>
#include <sys/types.h>
#include <psptypes.h>
#include <pspthreadman.h>
#include <pspnet_inet.h>

#define SELECT_POLLING_DELAY_IN_US 2000
#define __FILENO_MAX 1024

/* Internal PSPSDK libcglue descriptor map definitions (verified against DWARF & fdman.h) */
typedef enum {
    __DESCRIPTOR_TYPE_FILE   = 0,
    __DESCRIPTOR_TYPE_FOLDER = 1,
    __DESCRIPTOR_TYPE_PIPE   = 2,
    __DESCRIPTOR_TYPE_SOCKET = 3,
    __DESCRIPTOR_TYPE_TTY    = 4
} __fdman_fd_types;

typedef struct {
    uint32_t descriptor;
    uint32_t flags;
    uint32_t ref_count;
    char *filename;
    uint8_t type;
} __descriptormap_type;

extern __descriptormap_type *__descriptormap[__FILENO_MAX];

/* Native PSP NetInet fd_set (256 bits = 32 bytes) */
typedef struct {
    uint32_t fds_bits[8];
} SceNetInetFdSet32;

static inline void sce_fd_zero(SceNetInetFdSet32 *set) {
    memset(set, 0, sizeof(SceNetInetFdSet32));
}

static inline void sce_fd_set(int sce_fd, SceNetInetFdSet32 *set) {
    if (sce_fd >= 0 && sce_fd < 256) {
        set->fds_bits[sce_fd / 32] |= (1U << (sce_fd % 32));
    }
}

static inline int sce_fd_isset(int sce_fd, const SceNetInetFdSet32 *set) {
    if (sce_fd >= 0 && sce_fd < 256) {
        return (set->fds_bits[sce_fd / 32] & (1U << (sce_fd % 32))) != 0;
    }
    return 0;
}

/* Map PSP network error code to standard Newlib POSIX errno */
static inline int map_psp_net_errno(int net_err) {
    if (net_err > 0 && net_err < 200) {
        return net_err; /* Standard POSIX matching errno */
    }
    switch ((uint32_t)net_err) {
        case 0x80410003: return EINVAL;
        case 0x80410004: return ENOENT;
        case 0x80410005: return ENOMEM;
        default: break;
    }
    return (net_err > 0) ? net_err : EBADF;
}

/*
 * Single poll iteration across monitored descriptors.
 * Returns:
 *   > 0 : number of distinct ready file descriptors (sets updated)
 *     0 : no descriptors ready
 *    -1 : error (errno set)
 */
static int __compat_poll_select(int n, fd_set *readfds, fd_set *writefds, fd_set *exceptfds)
{
    int fd;
    int distinct_count = 0;
    fd_set ready_readfds, ready_writefds, ready_exceptfds;
    SceKernelMppInfo pipe_info;
    struct SceNetInetTimeval scetv;
    SceNetInetFdSet32 sceread, scewrite, sceexcept;

    FD_ZERO(&ready_readfds);
    FD_ZERO(&ready_writefds);
    FD_ZERO(&ready_exceptfds);

    pipe_info.size = sizeof(pipe_info);
    scetv.tv_sec = 0;
    scetv.tv_usec = 0;

    for (fd = 0; fd < n; fd++) {
        int check_read   = (readfds != NULL)   && FD_ISSET(fd, readfds);
        int check_write  = (writefds != NULL)  && FD_ISSET(fd, writefds);
        int check_except = (exceptfds != NULL) && FD_ISSET(fd, exceptfds);

        if (!check_read && !check_write && !check_except) {
            continue;
        }

        /* Check descriptor validity against __descriptormap */
        if (fd >= __FILENO_MAX || __descriptormap[fd] == NULL) {
            errno = EBADF;
            return -1;
        }

        int fd_is_ready = 0;

        switch (__descriptormap[fd]->type) {
            case __DESCRIPTOR_TYPE_PIPE: {
                SceUID pipe_id = (SceUID)__descriptormap[fd]->descriptor;
                if (check_read) {
                    if (sceKernelReferMsgPipeStatus(pipe_id, &pipe_info) == 0) {
                        if (pipe_info.bufSize != pipe_info.freeSize) {
                            FD_SET(fd, &ready_readfds);
                            fd_is_ready = 1;
                        }
                    } else {
                        FD_SET(fd, &ready_exceptfds);
                        fd_is_ready = 1;
                    }
                }
                if (check_write) {
                    if (sceKernelReferMsgPipeStatus(pipe_id, &pipe_info) == 0) {
                        if (pipe_info.freeSize > 0) {
                            FD_SET(fd, &ready_writefds);
                            fd_is_ready = 1;
                        }
                    } else {
                        FD_SET(fd, &ready_exceptfds);
                        fd_is_ready = 1;
                    }
                }
                break;
            }

            case __DESCRIPTOR_TYPE_FILE: {
                /* Regular files are immediately ready for I/O under POSIX */
                if (check_read) {
                    FD_SET(fd, &ready_readfds);
                    fd_is_ready = 1;
                }
                if (check_write) {
                    FD_SET(fd, &ready_writefds);
                    fd_is_ready = 1;
                }
                break;
            }

            case __DESCRIPTOR_TYPE_TTY: {
                /* Terminal output is immediately writable */
                if (check_write) {
                    FD_SET(fd, &ready_writefds);
                    fd_is_ready = 1;
                }
                if (check_read) {
                    FD_SET(fd, &ready_readfds);
                    fd_is_ready = 1;
                }
                break;
            }

            case __DESCRIPTOR_TYPE_SOCKET: {
                int sce_fd = (int)__descriptormap[fd]->descriptor;
                if (sce_fd < 0 || sce_fd >= 256) {
                    errno = EBADF;
                    return -1;
                }

                sce_fd_zero(&sceread);
                sce_fd_zero(&scewrite);
                sce_fd_zero(&sceexcept);

                if (check_read)   sce_fd_set(sce_fd, &sceread);
                if (check_write)  sce_fd_set(sce_fd, &scewrite);
                if (check_except) sce_fd_set(sce_fd, &sceexcept);

                /*
                 * Query native network stack with safe 32-byte buffers.
                 * Timeout is {0, 0} for immediate status probe.
                 */
                errno = 0;
                int sce_ret = sceNetInetSelect(
                    sce_fd + 1,
                    check_read   ? (fd_set *)(void *)&sceread   : NULL,
                    check_write  ? (fd_set *)(void *)&scewrite  : NULL,
                    check_except ? (fd_set *)(void *)&sceexcept : NULL,
                    &scetv
                );

                if (sce_ret > 0) {
                    if (check_read && sce_fd_isset(sce_fd, &sceread)) {
                        FD_SET(fd, &ready_readfds);
                        fd_is_ready = 1;
                    }
                    if (check_write && sce_fd_isset(sce_fd, &scewrite)) {
                        FD_SET(fd, &ready_writefds);
                        fd_is_ready = 1;
                    }
                    if (check_except && sce_fd_isset(sce_fd, &sceexcept)) {
                        FD_SET(fd, &ready_exceptfds);
                        fd_is_ready = 1;
                    }
                } else if (sce_ret < 0) {
                    /* Native call error: MUST NOT be treated as exceptional readiness */
                    int net_err = sceNetInetGetErrno();
                    errno = map_psp_net_errno(net_err);
                    return -1;
                }
                break;
            }

            case __DESCRIPTOR_TYPE_FOLDER:
            default:
                /* Directory or unknown descriptor cannot be selected */
                errno = EBADF;
                return -1;
        }

        /* POSIX rule: count distinct descriptors that are ready */
        if (fd_is_ready) {
            distinct_count++;
        }
    }

    if (distinct_count > 0) {
        if (readfds != NULL)   *readfds   = ready_readfds;
        if (writefds != NULL)  *writefds  = ready_writefds;
        if (exceptfds != NULL) *exceptfds = ready_exceptfds;
    }

    return distinct_count;
}

/*
 * Public POSIX select() function.
 * Overrides libcglue's select() via standard ELF symbol resolution.
 */
int select(int n, fd_set *readfds, fd_set *writefds, fd_set *exceptfds, struct timeval *timeout)
{
    /* 1. Validate n against POSIX bounds and Newlib FD_SETSIZE */
    if (n < 0 || n > FD_SETSIZE) {
        errno = EINVAL;
        return -1;
    }

    /* 2. Validate timeout values per POSIX */
    SceInt64 timeout_us = 0;
    int has_timeout = 0;
    if (timeout != NULL) {
        if (timeout->tv_sec < 0 || timeout->tv_usec < 0 || timeout->tv_usec >= 1000000) {
            errno = EINVAL;
            return -1;
        }
        timeout_us = (SceInt64)timeout->tv_sec * 1000000LL + timeout->tv_usec;
        has_timeout = 1;
    }

    /* 3. Handle pure timer case (n == 0 or all sets NULL) */
    if (n == 0 || (readfds == NULL && writefds == NULL && exceptfds == NULL)) {
        if (has_timeout) {
            /* Safely delay in slices <= 1s to prevent 32-bit truncation */
            SceInt64 remaining = timeout_us;
            while (remaining > 0) {
                SceUInt slice = (remaining > 1000000LL) ? 1000000U : (SceUInt)remaining;
                sceKernelDelayThread(slice);
                remaining -= slice;
            }
            if (readfds != NULL)   FD_ZERO(readfds);
            if (writefds != NULL)  FD_ZERO(writefds);
            if (exceptfds != NULL) FD_ZERO(exceptfds);
            return 0;
        } else {
            /* Infinite block requested with no descriptors: sleep indefinitely */
            for (;;) {
                sceKernelDelayThread(1000000);
            }
        }
    }

    /* 4. Non-blocking poll (timeout == {0, 0}) */
    if (has_timeout && timeout_us == 0) {
        int count = __compat_poll_select(n, readfds, writefds, exceptfds);
        if (count == 0) {
            if (readfds != NULL)   FD_ZERO(readfds);
            if (writefds != NULL)  FD_ZERO(writefds);
            if (exceptfds != NULL) FD_ZERO(exceptfds);
        }
        return count;
    }

    /* 5. Timed or blocking polling loop */
    SceInt64 start_time = sceKernelGetSystemTimeWide();

    for (;;) {
        int count = __compat_poll_select(n, readfds, writefds, exceptfds);
        if (count > 0) {
            return count;
        }
        if (count < 0) {
            return -1;
        }

        /* Check timeout expiration */
        if (has_timeout) {
            SceInt64 elapsed = sceKernelGetSystemTimeWide() - start_time;
            if (elapsed >= timeout_us) {
                /* POSIX requirement: on timeout, all output sets must be empty */
                if (readfds != NULL)   FD_ZERO(readfds);
                if (writefds != NULL)  FD_ZERO(writefds);
                if (exceptfds != NULL) FD_ZERO(exceptfds);
                return 0;
            }

            SceInt64 remaining = timeout_us - elapsed;
            SceUInt sleep_delay = (remaining < SELECT_POLLING_DELAY_IN_US)
                                ? (SceUInt)remaining
                                : SELECT_POLLING_DELAY_IN_US;
            sceKernelDelayThread(sleep_delay);
        } else {
            /* timeout == NULL: block until ready or error */
            sceKernelDelayThread(SELECT_POLLING_DELAY_IN_US);
        }
    }
}
