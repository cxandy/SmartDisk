/* Complete an upload only after flushing and closing its temporary file.
 * POSIX operations are also exercised with real files and fault injection on host. */
#pragma once
#include <stdbool.h>
#include <errno.h>
#include <stdio.h>
#ifndef _WIN32
#include <unistd.h>
#endif

typedef struct {
    bool success;
    bool physical_error;
    bool backup_retained;
} file_commit_result_t;

static inline bool file_physical_error(void) { return errno == EIO || errno == ENODEV; }

static inline file_commit_result_t file_commit_upload(int fd, const char *temporary,
        const char *target, const char *backup, bool existed, bool complete, bool failed)
{
    file_commit_result_t r = {0};
    if (complete && !failed && fsync(fd) != 0) {
        r.physical_error |= file_physical_error(); failed = true;
    }
    if (close(fd) != 0) { r.physical_error |= file_physical_error(); failed = true; }
    bool saved = false;
    if (complete && !failed && existed) {
        if (!backup) failed = true;
        else if (rename(target, backup) != 0) {
            r.physical_error |= file_physical_error(); failed = true;
        } else saved = true;
    }
    if (complete && !failed && rename(temporary, target) != 0) {
        r.physical_error |= file_physical_error(); failed = true;
    }
    r.success = complete && !failed;
    if (!r.success) {
        if (unlink(temporary) != 0) r.physical_error |= file_physical_error();
        if (saved && rename(backup, target) != 0) {
            r.physical_error |= file_physical_error(); r.backup_retained = true;
        }
    } else if (saved && unlink(backup) != 0) {
        r.physical_error |= file_physical_error(); r.backup_retained = true;
    }
    return r;
}
