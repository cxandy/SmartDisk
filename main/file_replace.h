#pragma once
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#ifndef _WIN32
#include <unistd.h>
#endif
/* Caller has closed/flushed source and checked a unique, absent backup path.
 * Never remove source on failure. Retain backup if rollback cannot complete. */
static inline int file_replace(const char *source, const char *target,
                               const char *backup, bool *backup_retained) {
  *backup_retained = false;
  if (rename(target, backup))
    return -1;
  if (rename(source, target)) {
    int saved = errno;
    if (rename(backup, target))
      *backup_retained = true;
    errno = saved;
    return -1;
  }
  if (unlink(backup))
    *backup_retained = true;
  return 0;
}
